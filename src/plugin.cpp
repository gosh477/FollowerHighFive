// Follower High Five: connects the logic in HighFive.h to Skyrim.
//
// Each frame:
//   PlayerCharacter::Update  -> runs the state machine and picks where the palms go
//   UpdateAnimation          -> after the game poses an actor, bends the arm on top
//
// Near the follower the player's movement input is replaced for a moment (the guided walk),
// so they line up and pass at a walk. The legs still use the normal walking animation.
// The left arm, upper spine, neck and shoulder are moved on top of whatever is playing.
#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>

// windows.h arrives through DirectXTK and renames PlaySound and GetObject.
#undef PlaySound
#undef GetObject

#include "ClapSound.h"
#include "HighFiveConfig.h"
#include "InputRoute.h"
#include "Menu.h"

#include <array>
#include <atomic>
#include <chrono>
#include <format>
#include <fstream>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <vector>

namespace
{
	namespace log = SKSE::log;

	constexpr RE::FormID kPlayerID = 0x14;

	hf::Config g_config;

	// NPC animation may run on worker threads, so everything shared sits behind one lock.
	std::mutex               g_lock;
	hf::HighFive             g_highFive;
	std::optional<hf::Body>  g_playerBody;
	std::optional<hf::Body>  g_followerBody;
	std::atomic<RE::FormID>  g_followerID{ 0 };
	std::atomic<bool>        g_awake{ false };  // false = hooks do nothing at all
	std::atomic<bool>        g_forced{ false };    // key: the follower holds out a hand
	std::atomic<bool>        g_called{ false };    // key: you raise yours
	std::atomic<int>         g_capture{ 0 };       // the menu is waiting for a new key: 1 = raise hand, 2 = follower
	std::atomic<bool>        g_captured{ false };  // it got one, so save
	std::atomic<RE::FormID>  g_comingID{ 0 };      // follower who has been told to come over
	std::atomic<RE::FormID>  g_releaseID{ 0 };     // the same, from a loaded save
	std::atomic<long long>   g_menuDrawn{ 0 };     // when the menu page was last on screen, in ms
	std::atomic<bool>        g_steering{ false };  // the guided walk has the controls
	hf::Vec3                 g_steerDir;           // main thread only
	struct StickPush
	{
		float x{ 0 }, y{ 0 };
	};
	std::atomic<StickPush>   g_stick;              // read by the input thread
	float                    g_steerPace{ 1.0f };
	bool                     g_wasRunning{ true };
	bool                     g_canSteer{ false };
	hf::Turner               g_turner;
	std::atomic<int>         g_playerPoses{ 0 };    // how often the animation hooks ran, for the log
	std::atomic<int>         g_followerPoses{ 0 };

	// ------------------------------------------------------------ conversions

	hf::Vec3 From(const RE::NiPoint3& p) { return { p.x, p.y, p.z }; }

	hf::Xform From(const RE::NiTransform& t)
	{
		hf::Xform r;
		for (int i = 0; i < 3; ++i)
			for (int j = 0; j < 3; ++j)
				r.rot.m[i][j] = t.rotate.entry[i][j];
		r.pos = From(t.translate);
		r.scale = t.scale;
		return r;
	}

	void SetRotation(RE::NiAVObject* node, const hf::Mat3& m)
	{
		for (int i = 0; i < 3; ++i)
			for (int j = 0; j < 3; ++j)
				node->local.rotate.entry[i][j] = m.m[i][j];
	}

	// node->world can be a frame old at this point, so build it from the local transforms.
	hf::Xform WorldOf(const RE::NiAVObject* node)
	{
		hf::Xform r = From(node->local);
		for (const RE::NiAVObject* p = node->parent; p; p = p->parent)
			r = From(p->local) * r;
		return r;
	}

	// ------------------------------------------------------------ skeleton

	struct Bones
	{
		RE::NiAVObject* upper{ nullptr };
		RE::NiAVObject* fore{ nullptr };
		RE::NiAVObject* hand{ nullptr };
		hf::Mat3        beforeFore;  // rotation of any extra bones between upper arm and forearm
		hf::Mat3        beforeHand;  // same, between forearm and hand
		hf::Arm         arm;
	};

	RE::NiAVObject* FindBelow(RE::NiAVObject* from, const RE::BSFixedString& name)
	{
		const auto node = from ? from->AsNode() : nullptr;
		if (!node)
			return nullptr;
		for (const auto& child : node->GetChildren()) {
			if (!child)
				continue;
			if (child->name == name)
				return child.get();
			if (const auto found = FindBelow(child.get(), name))
				return found;
		}
		return nullptr;
	}

	// Transform of node relative to one of its ancestors.
	hf::Xform RelativeTo(const RE::NiAVObject* ancestor, const RE::NiAVObject* node)
	{
		hf::Xform r;
		for (const RE::NiAVObject* n = node; n && n != ancestor; n = n->parent)
			r = From(n->local) * r;
		return r;
	}

	// Writes every bone name with its depth, so an unusual skeleton can be understood from the log.
	void DumpBones(const RE::NiAVObject* from, int depth, int& budget)
	{
		if (!from || budget <= 0)
			return;
		--budget;
		log::info("  {}{}", std::string(static_cast<std::size_t>(depth), '-'), from->name.c_str());
		if (const auto node = const_cast<RE::NiAVObject*>(from)->AsNode())
			for (const auto& child : node->GetChildren())
				DumpBones(child.get(), depth + 1, budget);
	}

	// Follows the arm down from an upper arm bone. Extra bones in between are fine.
	std::optional<Bones> FollowArm(RE::NiAVObject* upper, const char** missing)
	{
		static const RE::BSFixedString foreName("NPC L Forearm [LLar]");
		static const RE::BSFixedString handName("NPC L Hand [LHnd]");
		static const RE::BSFixedString indexName("NPC L Finger10 [LF10]");
		static const RE::BSFixedString middleName("NPC L Finger20 [LF20]");
		static const RE::BSFixedString pinkyName("NPC L Finger40 [LF40]");

		auto fail = [&](const RE::BSFixedString& name) {
			if (missing)
				*missing = name.c_str();
			return std::nullopt;
		};
		Bones b;
		b.upper = upper;
		if (b.fore = FindBelow(upper, foreName); !b.fore)
			return fail(foreName);
		if (b.hand = FindBelow(b.fore, handName); !b.hand)
			return fail(handName);
		const auto* index = FindBelow(b.hand, indexName);
		const auto* middle = FindBelow(b.hand, middleName);
		const auto* pinky = FindBelow(b.hand, pinkyName);
		if (!index)
			return fail(indexName);
		if (!middle)
			return fail(middleName);
		if (!pinky)
			return fail(pinkyName);

		b.beforeFore = RelativeTo(upper, b.fore->parent).rot;
		b.beforeHand = RelativeTo(b.fore, b.hand->parent).rot;
		b.arm.parent = upper->parent ? WorldOf(upper->parent) : hf::Xform{};
		b.arm.upper = From(upper->local);
		b.arm.fore = RelativeTo(upper, b.fore);
		b.arm.hand = RelativeTo(b.fore, b.hand);
		b.arm.index = RelativeTo(b.hand, index).pos;
		b.arm.middle = RelativeTo(b.hand, middle).pos;
		b.arm.pinky = RelativeTo(b.hand, pinky).pos;
		b.arm.rightHand = false;
		return b;
	}

	// Armour can carry loose copies of these bones, so keep looking until a complete arm turns up.
	std::optional<Bones> FindArmBelow(RE::NiAVObject* from, const char** missing)
	{
		static const RE::BSFixedString upperName("NPC L UpperArm [LUar]");
		if (!from)
			return std::nullopt;
		if (from->name == upperName)
			if (auto arm = FollowArm(from, missing))
				return arm;
		if (const auto node = from->AsNode())
			for (const auto& child : node->GetChildren())
				if (auto arm = FindArmBelow(child.get(), missing))
					return arm;
		return std::nullopt;
	}

	std::optional<Bones> FindArm(RE::NiAVObject* root, const char** missing = nullptr)
	{
		if (missing)
			*missing = root ? "NPC L UpperArm [LUar]" : "the whole skeleton";
		return FindArmBelow(root, missing);
	}

	// Every bone a high five moves, in a fixed order.
	struct Rig
	{
		enum Slot
		{
			kSpine1,
			kSpine2,
			kNeck,
			kClavicle,
			kUpper,
			kFore,
			kHand,
			kFingers,  // four fingers, three bones each
			kCount = kFingers + 12
		};
		std::array<RE::NiAVObject*, kCount> bone{};
	};

	Rig GatherRig(const Bones& arm)
	{
		static const RE::BSFixedString spine1("NPC Spine1 [Spn1]"), spine2("NPC Spine2 [Spn2]"), neck("NPC Neck [Neck]"), clavicle("NPC L Clavicle [LClv]");
		static const RE::BSFixedString fingers[4][3] = {
			{ "NPC L Finger10 [LF10]", "NPC L Finger11 [LF11]", "NPC L Finger12 [LF12]" },
			{ "NPC L Finger20 [LF20]", "NPC L Finger21 [LF21]", "NPC L Finger22 [LF22]" },
			{ "NPC L Finger30 [LF30]", "NPC L Finger31 [LF31]", "NPC L Finger32 [LF32]" },
			{ "NPC L Finger40 [LF40]", "NPC L Finger41 [LF41]", "NPC L Finger42 [LF42]" },
		};
		Rig rig;
		for (auto n = static_cast<RE::NiAVObject*>(arm.upper->parent); n; n = n->parent) {
			if (n->name == clavicle)
				rig.bone[Rig::kClavicle] = n;
			else if (n->name == spine2)
				rig.bone[Rig::kSpine2] = n;
			else if (n->name == spine1)
				rig.bone[Rig::kSpine1] = n;
		}
		rig.bone[Rig::kNeck] = FindBelow(rig.bone[Rig::kSpine2], neck);
		rig.bone[Rig::kUpper] = arm.upper;
		rig.bone[Rig::kFore] = arm.fore;
		rig.bone[Rig::kHand] = arm.hand;
		for (int i = 0; i < 4; ++i) {
			const auto base = FindBelow(arm.hand, fingers[i][0]);
			const auto mid = FindBelow(base, fingers[i][1]);
			const auto tip = FindBelow(mid, fingers[i][2]);
			if (!tip)
				continue;
			rig.bone[Rig::kFingers + i * 3] = base;
			rig.bone[Rig::kFingers + i * 3 + 1] = mid;
			rig.bone[Rig::kFingers + i * 3 + 2] = tip;
		}
		return rig;
	}

	// Remembers what we wrote to each bone and what was there before. If our own pose is still in place
	// (the game didn't animate the bone again), it is taken off first, so movement never piles up.
	class PoseMemory
	{
	public:
		bool TakeOff(const Rig& rig)
		{
			bool changed = false;
			for (std::size_t i = 0; i < rig.bone.size(); ++i) {
				const auto node = rig.bone[i];
				auto&      m = slots[i];
				if (node && node == m.node && node->local.rotate == m.written) {
					node->local.rotate = m.original;
					changed = true;
				}
				m.node = node;
				if (node)
					m.original = m.written = node->local.rotate;
			}
			return changed;
		}
		void PutOn(const Rig& rig)
		{
			for (std::size_t i = 0; i < rig.bone.size(); ++i)
				if (rig.bone[i])
					slots[i].written = rig.bone[i]->local.rotate;
		}

	private:
		struct Slot
		{
			const RE::NiAVObject* node{ nullptr };  // only compared, never followed
			RE::NiMatrix3         original, written;
		};
		std::array<Slot, Rig::kCount> slots{};
	};

	// Turns a bone by a rotation given in world space.
	void TurnBone(RE::NiAVObject* node, const hf::Mat3& turn)
	{
		if (!node || !node->parent)
			return;
		const auto parent = WorldOf(node->parent).rot;
		SetRotation(node, parent.Transpose() * turn * parent * From(node->local).rot);
	}

	// Spreads the twist and lean over the upper spine, keeps the eyes forward, and lifts the shoulder.
	void MoveUpperBody(const Rig& rig, const hf::BodyPose& body, float heading)
	{
		constexpr float  rad = 0.01745329f;
		const hf::Vec3   up{ 0, 0, 1 }, forward{ std::sin(heading), std::cos(heading), 0 };
		const hf::Vec3   left = hf::Cross(up, forward);
		const auto       spine1 = rig.bone[Rig::kSpine1], spine2 = rig.bone[Rig::kSpine2];
		const float      share = spine1 && spine2 ? 0.5f : 1.0f;
		const auto       turn = hf::AxisAngle(up, body.twist * share * rad) * hf::AxisAngle(left, body.lean * share * rad);
		TurnBone(spine1, turn);
		TurnBone(spine2, turn);
		if (spine1 || spine2)
			TurnBone(rig.bone[Rig::kNeck], hf::AxisAngle(up, -0.7f * body.twist * rad) * hf::AxisAngle(left, (body.nod - 0.5f * body.lean) * rad));
		TurnBone(rig.bone[Rig::kClavicle], hf::AxisAngle(forward, body.shrug * rad));
	}

	void OpenHand(const Rig& rig, const hf::Arm& arm, float weight)
	{
		constexpr float fan[4] = { 0.10f, 0.02f, -0.06f, -0.16f };
		const auto      palm = hf::MeasurePalm(arm);
		for (int i = 0; i < 4; ++i) {
			const auto base = rig.bone[Rig::kFingers + i * 3];
			const auto mid = rig.bone[Rig::kFingers + i * 3 + 1];
			const auto tip = rig.bone[Rig::kFingers + i * 3 + 2];
			if (!base)
				continue;
			// Like the arm, fingers can have extra bones in between on custom skeletons.
			const auto hand = rig.bone[Rig::kHand];
			const auto open = hf::OpenFinger({ RelativeTo(hand, base), RelativeTo(base, mid), RelativeTo(mid, tip) }, palm, fan[i], weight * 0.92f);
			SetRotation(base, RelativeTo(hand, base->parent).rot.Transpose() * open.base.rot);
			SetRotation(mid, RelativeTo(base, mid->parent).rot.Transpose() * open.mid.rot);
			SetRotation(tip, RelativeTo(mid, tip->parent).rot.Transpose() * open.tip.rot);
		}
	}

	hf::Body MeasureBody(RE::Actor* actor, const hf::Arm& arm)
	{
		const float angle = actor->GetAngleZ();
		hf::Body    body;
		body.shoulder = (arm.parent * arm.upper).pos;
		body.feet = From(actor->GetPosition());
		body.forward = { std::sin(angle), std::cos(angle), 0.0f };
		body.reach = hf::ArmReach(arm);
		body.palm = hf::Length(hf::MeasurePalm(arm).centre) * arm.parent.scale;
		return body;
	}

	// What the last pose did to the player's arm. Only used to explain a hand that ended up in the wrong place.
	struct ArmReport
	{
		float         weight{ 0 }, distance{ 0 }, reach{ 0 };
		bool          reached{ false };
		RE::NiMatrix3 upper, fore;
	};
	ArmReport g_armReport;

	// Measures the arm for the state machine, then poses the actor if a high five is under way.
	// Safe to run more than once per frame.
	void PoseActor(RE::Actor* actor, bool isPlayer)
	{
		static PoseMemory memories[2];
		++(isPlayer ? g_playerPoses : g_followerPoses);
		const auto found = FindArm(actor->Get3D(false));
		if (!found) {
			const std::scoped_lock l(g_lock);
			(isPlayer ? g_playerBody : g_followerBody).reset();
			return;
		}
		const auto rig = GatherRig(*found);
		auto&      memory = memories[isPlayer ? 0 : 1];
		const bool tookOff = memory.TakeOff(rig);
		auto       bones = FollowArm(found->upper, nullptr);
		if (!bones)
			return;

		hf::HandPose pose;
		{
			const auto             body = MeasureBody(actor, bones->arm);
			const std::scoped_lock l(g_lock);
			(isPlayer ? g_playerBody : g_followerBody) = body;
			pose = isPlayer ? g_highFive.player.out : g_highFive.follower.out;
		}
		const auto top = rig.bone[Rig::kSpine1] ? rig.bone[Rig::kSpine1] : rig.bone[Rig::kSpine2] ? rig.bone[Rig::kSpine2] : found->upper;
		const auto refresh = [top] {
			RE::NiUpdateData update;
			update.time = 0.0f;
			update.flags = RE::NiUpdateData::Flag::kDirty;
			top->Update(update);
		};
		if (!pose.Visible()) {
			if (tookOff)
				refresh();
			return;
		}

		// Body first, then the arm, so the palm still lands exactly on target.
		MoveUpperBody(rig, pose.body, actor->GetAngleZ());
		bones = FollowArm(found->upper, nullptr);
		if (bones && pose.weight > 0.0f) {
			const auto solved = hf::SolveArm(bones->arm, pose.goal, pose.weight);
			SetRotation(bones->upper, solved.upper);
			SetRotation(bones->fore, bones->beforeFore.Transpose() * solved.fore);
			SetRotation(bones->hand, bones->beforeHand.Transpose() * solved.hand);
			if (isPlayer) {
				const auto shoulder = (bones->arm.parent * bones->arm.upper).pos;
				g_armReport = { pose.weight, hf::Length(pose.goal.point - shoulder), hf::ArmReach(bones->arm), solved.reached,
					bones->upper->local.rotate, bones->fore->local.rotate };
			}
			if (g_config.openHand)
				OpenHand(rig, bones->arm, hf::Smooth(pose.weight * 2.0f));
		}
		memory.PutOn(rig);
		refresh();
	}

	// ------------------------------------------------------------ who can high five

	// Returns nullptr when the actor can high five, otherwise the reason they can't.
	const char* Blocker(RE::Actor* actor)
	{
		if (!actor || !actor->Is3DLoaded())
			return "not loaded";
		if (actor->IsDead())
			return "dead";
		if (actor->IsInCombat())
			return "in combat";
		const auto state = actor->AsActorState();
		if (state->IsWeaponDrawn())
			return "weapon is drawn";
		if (state->IsBleedingOut())
			return "bleeding out";
		if (state->IsSwimming())
			return "swimming";
		if (state->IsSneaking())
			return "sneaking";
		if (state->GetSitSleepState() != RE::SIT_SLEEP_STATE::kNormal)
			return "sitting, sleeping or using furniture";
		if (actor->IsOnMount())
			return "riding";
		if (actor->IsInKillMove())
			return "in a killmove";
		if (actor->IsInRagdollState())
			return "ragdolling";
		if (const auto held = actor->GetEquippedObject(true); held && held->Is(RE::FormType::Light))
			return "holding a torch in the left hand";
		return nullptr;
	}

	const char* PlayerBlocker(RE::PlayerCharacter* player)
	{
		// Camera mods can swap out the standard third person state, so only rule out first person.
		const auto camera = RE::PlayerCamera::GetSingleton();
		if (!camera || camera->IsInFirstPerson())
			return "in first person";
		const auto controls = RE::ControlMap::GetSingleton();
		if (!controls || !controls->IsMovementControlsEnabled())
			return "movement controls are locked";
		return Blocker(player);
	}

	// Nearest follower who can high five. If there is none, why explains the closest miss.
	RE::NiPointer<RE::Actor> NearestFollower(RE::PlayerCharacter* player, std::string& why)
	{
		RE::NiPointer<RE::Actor> best;
		why = "No follower found nearby";
		const auto lists = RE::ProcessLists::GetSingleton();
		if (!lists)
			return best;
		float bestDistance = g_config.play.offerRange;
		float missDistance = 1e9f;
		for (const auto& handle : lists->highActorHandles) {
			const auto actor = handle.get();
			if (!actor || !actor->IsPlayerTeammate())
				continue;
			const float distance = actor->GetPosition().GetDistance(player->GetPosition());
			const char* blocker = Blocker(actor.get());
			if (!blocker && !FindArm(actor->Get3D(false)))
				blocker = "skeleton has no usable left arm";
			if (!blocker && distance >= g_config.play.offerRange)
				blocker = "too far away";
			if (!blocker) {
				if (distance < bestDistance) {
					bestDistance = distance;
					best = actor;
				}
			} else if (distance < missDistance) {
				missDistance = distance;
				why = std::format("{} can't: {} ({:.0f} units away)", actor->GetName(), blocker, distance);
			}
		}
		return best;
	}

	// ------------------------------------------------------------ per-frame logic

	void Say(const char* text)
	{
		log::info("{}", text);
		if (g_config.messages)
			RE::SendHUDMessage::ShowHUDMessage(text);
	}

	// Eyes stay on the player throughout. The body only turns while mayTurn is set.
	void FacePlayer(RE::Actor* follower, RE::PlayerCharacter* player, bool mayTurn, float dt)
	{
		if (const auto process = follower->GetActorRuntimeData().currentProcess) {
			auto eyes = player->GetPosition();
			eyes.z += player->GetHeight() * 0.92f;
			process->SetHeadtrackTarget(follower, eyes);
		}
		if (!g_config.turnFollower || follower->IsMoving()) {
			g_turner.Reset();
			return;
		}
		const auto  to = player->GetPosition() - follower->GetPosition();
		const float diff = std::remainder(std::atan2(to.x, to.y) - follower->GetAngleZ(), 6.2831853f);
		const float turn = g_turner.Step(diff, mayTurn, dt);
		if (std::fabs(turn) > 0.0001f)
			follower->SetHeading(follower->GetAngleZ() + turn);
	}


	// Runs a method from the game's own Actor script. Returns false if the script engine won't take it.
	template <class... Args>
	bool CallActorScript(RE::Actor* actor, const char* name, Args... args)
	{
		const auto vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
		if (!vm)
			return false;
		RE::BSScript::Variable self;
		self.Pack(actor);
		auto object = self.GetObject();
		if (!object)
			return false;
		RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> nothing;
		return vm->DispatchMethodCall(object, name, RE::MakeFunctionArguments(std::move(args)...), nothing);
	}

	// Brings the follower over to the player.
	//
	// The game's "keep this offset from that actor" order with no offset at all simply means "go to them". It
	// outranks the follow package, which plain path requests do not. Unlike those it lasts until it is taken
	// back, so Stop() must follow, and OnSave below covers a save made in between.
	class WalkOver
	{
	public:
		void Update(RE::Actor* follower, RE::PlayerCharacter* player, float speed, float dt)
		{
			const float distance = hf::Length(From(player->GetPosition()) - From(follower->GetPosition()));
			if (g_comingID != follower->GetFormID()) {
				Stop();
				g_comingID = follower->GetFormID();
				asked = still = total = 0.0f;
				tries = 0;
				moving = false;
				const auto package = follower->GetCurrentPackage();
				log::info("Asking the follower to come over from {:.0f} units away (package {:08X}, AI {})", distance,
					package ? package->GetFormID() : 0, follower->IsAIEnabled() ? "on" : "off");
				Ask(follower, player);
				return;
			}
			asked += dt;
			total += dt;
			still = speed < 20.0f ? still + dt : 0.0f;
			if (!moving && speed > 50.0f) {
				moving = true;
				log::info("Follower set off after {:.1f}s, on try {} ({})", total, tries, Method());
			}
			// Turning round and setting off takes a moment, so give each try plenty of time.
			if (asked > 1.6f && still > 1.2f) {
				log::info("Follower is not moving, {:.0f} units away. Trying again", distance);
				Ask(follower, player);
			}
		}

		// Takes the order back. Safe to call at any time.
		static void Stop()
		{
			if (const RE::FormID id = g_comingID.exchange(0))
				Clear(RE::TESForm::LookupByID<RE::Actor>(id));
		}

		static void Clear(RE::Actor* follower)
		{
			if (follower && !CallActorScript(follower, "ClearKeepOffsetFromActor"))
				log::info("Could not release the follower");
		}

	private:
		float asked{ 0 }, still{ 0 }, total{ 0 };
		int   tries{ 0 };
		bool  moving{ false };

		// Every second try uses the other way of asking, in case a follower mod blocks the first.
		const char* Method() const { return tries % 2 == 1 ? "keep offset" : "path to player"; }

		void Ask(RE::Actor* follower, RE::PlayerCharacter* player)
		{
			++tries;
			asked = still = 0.0f;
			bool ok = false;
			if (tries % 2 == 1) {
				// Offset and angles are zero. Beyond 200 units they jog, then walk, and stop by themselves at 50.
				ok = CallActorScript(follower, "KeepOffsetFromActor", static_cast<RE::Actor*>(player), 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 200.0f, 50.0f);
			} else {
				Clear(follower);
				ok = CallActorScript(follower, "PathToReference", static_cast<RE::TESObjectREFR*>(player), 0.6f);
			}
			if (!ok)
				log::info("The script engine refused the request ({})", Method());
		}
	};
	WalkOver g_walkOver;

	// How far a hand is from where we put it last frame. Large = another mod or the game moved it.
	void LogHandError(const char* who, RE::Actor* actor, const hf::PalmGoal& goal)
	{
		const auto bones = FindArm(actor->Get3D(false));
		if (!bones)
			return;
		const auto hand = bones->arm.parent * bones->arm.upper * bones->arm.fore * bones->arm.hand;
		const auto palm = hand * hf::MeasurePalm(bones->arm).centre;
		const auto drawn = From(bones->hand->previousWorld) * hf::MeasurePalm(bones->arm).centre;
		const auto rig = GatherRig(*bones);
		int        fingers = 0;
		bool       extra = false;
		for (int i = 0; i < 4; ++i) {
			const auto base = rig.bone[Rig::kFingers + i * 3], mid = rig.bone[Rig::kFingers + i * 3 + 1], tip = rig.bone[Rig::kFingers + i * 3 + 2];
			fingers += base ? 1 : 0;
			extra = extra || (base && (base->parent != bones->hand || mid->parent != base || tip->parent != mid));
		}
		log::info("{} hand: {} of 4 fingers found{}", who, fingers, extra ? ", with extra bones in between" : "");
		log::info("{} palm is {:.1f} units from its target, {:.1f} when last drawn (hook calls: player {}, follower {})",
			who, hf::Length(palm - goal.point), hf::Length(drawn - goal.point), g_playerPoses.load(), g_followerPoses.load());
		if (hf::Length(palm - goal.point) > 12.0f) {
			const auto& r = g_armReport;
			const bool  kept = bones->upper->local.rotate == r.upper && bones->fore->local.rotate == r.fore;
			log::info("That is far off. Arm {} where we put it, target {} reach ({:.0f} units from the shoulder, arm is {:.0f}), strength {:.2f}, {}",
				kept ? "is still" : "is no longer", r.reached ? "within" : "out of", r.distance, r.reach, r.weight,
				actor->IsAnimationDriven() ? "an animation is driving the body" : "normal movement");
		}
	}

	// Some mods swallow key events, so the keyboard is also read directly.
	long long Milliseconds()
	{
		return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
	}

	bool KeysAllowed()
	{
		const auto ui = RE::UI::GetSingleton();
		const auto controls = RE::ControlMap::GetSingleton();
		return ui && controls && !g_capture && !ui->GameIsPaused() && !ui->IsMenuOpen(RE::Console::MENU_NAME) &&
		       controls->GetRuntimeData().textEntryCount == 0 && !menu::IsOpen();
	}

	void PollKeys()
	{
		static bool raiseDown = false, followerDown = false;
		// The menu was closed while it waited for a key, so stop waiting.
		if (g_capture && Milliseconds() - g_menuDrawn > 500)
			g_capture = 0;
		const auto  input = RE::BSInputDeviceManager::GetSingleton();
		const auto  keyboard = input ? input->GetKeyboard() : nullptr;
		if (!keyboard)
			return;
		const auto check = [&](std::uint32_t key, bool& wasDown, std::atomic<bool>& flag) {
			const bool down = key > 0 && key < 256 && keyboard->IsPressed(key);
			if (down && !wasDown && KeysAllowed())
				flag = true;
			wasDown = down;
		};
		check(g_config.raiseKey, raiseDown, g_called);
		check(g_config.followerKey, followerDown, g_forced);
	}

	// ------------------------------------------------------------ guided walk

	// Horizontal camera forward, which is what movement input is relative to.
	std::optional<hf::Vec3> CameraForward()
	{
		const auto camera = RE::PlayerCamera::GetSingleton();
		if (!camera || !camera->cameraRoot)
			return std::nullopt;
		auto forward = From(camera->cameraRoot->world.rotate.GetVectorY());
		forward.z = 0;
		if (hf::Length(forward) < 0.05f)
			return std::nullopt;
		return hf::Normalize(forward);
	}

	// How far the camera looks up or down, in degrees.
	float CameraTilt()
	{
		const auto camera = RE::PlayerCamera::GetSingleton();
		if (!camera || !camera->cameraRoot)
			return 0.0f;
		return std::asin(std::clamp(camera->cameraRoot->world.rotate.GetVectorY().z, -1.0f, 1.0f)) * 57.29578f;
	}

	// Which way the player is pushing, in world space.
	hf::Vec3 MoveWish()
	{
		const auto controls = RE::PlayerControls::GetSingleton();
		const auto forward = CameraForward();
		if (!controls || !forward)
			return {};
		const auto& move = controls->data.moveInputVec;
		return *forward * move.y + hf::Cross(*forward, { 0, 0, 1 }) * move.x;
	}

	// The guided walk works by standing in for the player's own input. Movement keys are held back and an
	// analog stick push toward the lane is fed in instead, before the game or any other mod sees the events.
	// Movement mods rebuild the direction from these events, so changing it any later gets undone.
	// Turns the direction to walk into a stick push, which is relative to the camera.
	void AimStick()
	{
		const float push = g_config.walkInput * g_steerPace;
		if (const auto forward = CameraForward())
			g_stick = StickPush{ hf::Dot(g_steerDir, hf::Cross(*forward, { 0, 0, 1 })) * push, hf::Dot(g_steerDir, *forward) * push };
	}

	struct InputHook
	{
		using Source = RE::BSTEventSource<RE::InputEvent*>;

		static bool Install()
		{
			REL::Relocation<std::uintptr_t> site{ RELOCATION_ID(67315, 68617), 0x7B };
			if (*reinterpret_cast<const std::uint8_t*>(site.address()) != 0xE8) {
				log::error("Input hook: unexpected code at the call site, guided walk is off");
				return false;
			}
			original = site.write_call<5>(Dispatch);
			log::info("Input hook installed");
			return true;
		}

		static bool IsMovement(RE::InputEvent* event)
		{
			if (const auto stick = event->AsThumbstickEvent())
				return stick->IsLeft();
			const auto names = RE::UserEvents::GetSingleton();
			if (!names || !event->AsButtonEvent())
				return false;
			const auto& name = event->QUserEvent();
			for (const auto* blocked : { &names->forward, &names->back, &names->strafeLeft, &names->strafeRight, &names->sprint,
					 &names->run, &names->jump, &names->sneak, &names->autoMove })
				if (name == *blocked)
					return true;
			return false;
		}

		static bool IsDirectionKey(RE::InputEvent* event)
		{
			const auto  names = RE::UserEvents::GetSingleton();
			const auto& name = event->QUserEvent();
			return names && (name == names->forward || name == names->back || name == names->strafeLeft || name == names->strafeRight);
		}

		static RE::ThumbstickEvent* Stick(float x, float y)
		{
			alignas(RE::ThumbstickEvent) static std::byte memory[sizeof(RE::ThumbstickEvent)]{};
			const auto stick = reinterpret_cast<RE::ThumbstickEvent*>(memory);
			static bool built = false;
			if (!built) {
				built = true;
				SKSE::stl::emplace_vtable<RE::ThumbstickEvent>(stick);
				stick->eventType = RE::INPUT_EVENT_TYPE::kThumbstick;
			}
			const auto names = RE::UserEvents::GetSingleton();
			stick->Init(RE::ThumbstickEvent::InputType::kLeftThumbstick, RE::INPUT_DEVICE::kGamepad, x, y, names ? names->move : RE::BSFixedString("Move"));
			stick->next = nullptr;
			return stick;
		}

		// An empty key event. It does nothing except show that the keyboard is in use again.
		static RE::InputEvent* KeyboardNudge()
		{
			static RE::ButtonEvent* nudge = RE::ButtonEvent::Create(RE::INPUT_DEVICE::kKeyboard, "", 0xFF, 0.0f, 0.0f);
			if (nudge)
				nudge->next = nullptr;
			return nudge;
		}

		static hf::EventKind Describe(RE::InputEvent* event)
		{
			hf::EventKind kind;
			kind.mouseMove = event->GetEventType() == RE::INPUT_EVENT_TYPE::kMouseMove;
			if (IsMovement(event)) {
				const auto button = event->AsButtonEvent();
				kind.moveStick = !button;
				kind.movementKey = button != nullptr;
				kind.directionKey = button && IsDirectionKey(event);
				kind.pressed = button && button->IsPressed();
			}
			return kind;
		}

		// Note: the game may call this from a different thread than the player update.
		static void Dispatch(Source* source, RE::InputEvent* const* events)
		{
			static hf::WalkStages stages;
			static bool           onGamepad = false;
			const auto            stage = stages.Next(g_steering);
			if (stage == hf::Stage::kOff) {
				original(source, events);
				return;
			}
			if (stage == hf::Stage::kStart) {
				onGamepad = false;
				for (auto e = events ? *events : nullptr; e; e = e->next)
					onGamepad = onGamepad || e->GetDevice() == RE::INPUT_DEVICE::kGamepad;
			}

			// Relink the list the way we want it, and put everything back afterwards.
			struct Undo
			{
				RE::InputEvent*  event;
				RE::InputEvent*  next;
				RE::ButtonEvent* changed;
				float            value, held;
			};
			static std::vector<Undo> undo;
			undo.clear();
			for (auto e = events ? *events : nullptr; e; e = e->next)
				undo.push_back({ e, e->next, nullptr, 0.0f, 0.0f });

			RE::InputEvent*  head = nullptr;
			RE::InputEvent** link = &head;
			const auto       append = [&](RE::InputEvent* event) {
				*link = event;
				link = &event->next;
			};
			if (stage == hf::Stage::kEnd)
				append(Stick(0.0f, 0.0f));  // first, so a real stick or key after it wins
			for (auto& u : undo) {
				const auto route = hf::RouteEvent(Describe(u.event), stage, onGamepad);
				if (route == hf::Route::kDrop)
					continue;
				if (route != hf::Route::kKeep) {
					u.changed = u.event->AsButtonEvent();
					auto& data = u.changed->GetRuntimeData();
					u.value = data.value;
					u.held = data.heldDownSecs;
					if (route == hf::Route::kAsReleased) {
						data.value = 0.0f;
						data.heldDownSecs = std::max(data.heldDownSecs, 0.01f);
					} else {
						data.heldDownSecs = 0.0f;
					}
				}
				append(u.event);
			}
			if (stage == hf::Stage::kStart || stage == hf::Stage::kWalk) {
				const auto push = g_stick.load();
				append(Stick(push.x, push.y));
			} else if (stage == hf::Stage::kEnd && !onGamepad) {
				if (const auto nudge = KeyboardNudge())
					append(nudge);
			}
			*link = nullptr;
			original(source, &head);
			for (auto& u : undo) {
				u.event->next = u.next;
				if (u.changed) {
					u.changed->GetRuntimeData().value = u.value;
					u.changed->GetRuntimeData().heldDownSecs = u.held;
				}
			}
		}

		static inline REL::Relocation<void(Source*, RE::InputEvent* const*)> original;
	};

	void ReleaseControls()
	{
		if (!g_steering.exchange(false))
			return;
		if (const auto controls = RE::PlayerControls::GetSingleton()) {
			controls->data.running = g_wasRunning;
		}
	}

	bool RayHits(RE::TES* tes, const RE::CFilter& filter, const hf::Vec3& from, const hf::Vec3& to)
	{
		const float     scale = RE::bhkWorld::GetWorldScale();
		RE::bhkPickData pick;
		pick.rayInput.from = RE::hkVector4(from.x * scale, from.y * scale, from.z * scale, 0.0f);
		pick.rayInput.to = RE::hkVector4(to.x * scale, to.y * scale, to.z * scale, 0.0f);
		pick.rayInput.filterInfo = filter;
		tes->Pick(pick);
		return pick.rayOutput.HasHit();
	}

	// Never walk anyone off a cliff or into a wall: every step needs ground, and the way must be open.
	bool IsClear(RE::PlayerCharacter* player, const hf::Plan& plan)
	{
		const auto tes = RE::TES::GetSingleton();
		if (!plan.valid || !tes)
			return false;
		RE::CFilter filter;
		player->GetCollisionFilterInfo(filter);
		filter.SetCollisionLayer(RE::COL_LAYER::kCharController);

		const hf::Vec3 stops[] = { plan.start, plan.beside, plan.exit };
		for (int leg = 0; leg < 2; ++leg) {
			auto       a = stops[leg];
			auto       b = stops[leg + 1];
			const auto steps = std::clamp(static_cast<int>(hf::Length(b - a) / 30.0f), 1, 22);
			for (int i = 1; i <= steps; ++i) {
				const auto p = hf::Lerp(a, b, static_cast<float>(i) / static_cast<float>(steps));
				if (!RayHits(tes, filter, p + hf::Vec3{ 0, 0, 50 }, p - hf::Vec3{ 0, 0, 60 }))
					return false;
			}
			a.z += 60;
			b.z += 60;
			if (RayHits(tes, filter, a, b))
				return false;
		}
		return true;
	}

	// ------------------------------------------------------------ every frame

	void Tick(RE::PlayerCharacter* player, float dt)
	{
		static bool        ticked = false;
		static bool        testing = false;   // this attempt came from one of the keys
		static float       waited = 0.0f;
		static bool        checkPlayer = false;
		static std::string lastWhy;
		static std::mt19937 random{ std::random_device{}() };
		if (dt <= 0.0f)
			return;

		if (!ticked) {
			ticked = true;
			log::info("Running. Keys: you {}, follower {}", g_config.raiseKey, g_config.followerKey);
			// Done this late so it wraps every other mod's hook on the same spot.
			g_canSteer = InputHook::Install();
		}
		PollKeys();
		const bool forced = g_forced.exchange(false);
		const bool called = g_called.exchange(false);

		hf::Phase phase;
		hf::PalmGoal playerGoal;
		{
			const std::scoped_lock l(g_lock);
			phase = g_highFive.GetPhase();
			playerGoal = g_highFive.player.out.goal;
		}
		if (forced || called) {
			log::info("{}", called ? "You raise a hand (key)" : "Follower key pressed");
			if (phase == hf::Phase::kIdle) {
				testing = true;
				waited = 0.0f;
				lastWhy.clear();
			}
		}

		RE::NiPointer<RE::Actor> follower;
		if (phase == hf::Phase::kWaiting) {
			std::string why;
			follower = NearestFollower(player, why);
			if (const char* mine = PlayerBlocker(player))
				why = std::format("You can't: {}", mine);
			else if (follower)
				why = std::format("Measuring {}", follower->GetName());
			const RE::FormID id = follower ? follower->GetFormID() : 0;
			if (g_followerID.exchange(id) != id) {
				const std::scoped_lock l(g_lock);
				g_followerBody.reset();  // wait for a fresh measurement
			}
			// Don't depend on the animation hooks to get started.
			const char* missing = nullptr;
			const auto  mine = FindArm(player->Get3D(false), &missing);
			const auto theirs = follower ? FindArm(follower->Get3D(false)) : std::nullopt;
			if (!mine) {
				why = std::format("Your skeleton is missing {}", missing);
				static bool dumped = false;
				if (!dumped) {
					dumped = true;
					int budget = 400;
					log::info("Player skeleton, for troubleshooting:");
					DumpBones(player->Get3D(false), 0, budget);
				}
			}
			{
				const std::scoped_lock l(g_lock);
				if (mine && !g_playerBody)
					g_playerBody = MeasureBody(player, mine->arm);
				if (theirs && !g_followerBody)
					g_followerBody = MeasureBody(follower.get(), theirs->arm);
			}
			// Say what is in the way, but only when it changes. The distance alone doesn't count.
			waited += dt;
			const auto key = why.substr(0, why.find(" ("));
			if (waited > 0.3f && key != lastWhy) {
				lastWhy = key;
				log::info("Waiting: {}", why);
				if (testing && g_config.messages)
					RE::SendHUDMessage::ShowHUDMessage(why.c_str());
			}
		} else if (phase >= hf::Phase::kOffer) {
			follower.reset(RE::TESForm::LookupByID<RE::Actor>(g_followerID.load()));
		}

		hf::Input in;
		in.dt = std::min(dt, 0.1f);
		in.playerInCombat = player->IsInCombat();
		in.playerFree = !PlayerBlocker(player);
		in.force = forced;
		in.call = called;
		in.wish = g_steering ? g_steerDir : MoveWish();
		in.roll = std::uniform_real_distribution<float>(0.0f, 1.0f)(random);

		// The ray casts are the only costly part, so only do them up close and ten times a second.
		static bool  clear = false;
		static float recheck = 0.0f;
		recheck -= dt;
		if (phase == hf::Phase::kOffer && g_config.play.takeover && g_canSteer && !g_steering) {
			if (recheck <= 0.0f) {
				recheck = 0.1f;
				hf::Plan plan;
				{
					const std::scoped_lock l(g_lock);
					if (g_playerBody && g_followerBody) {
						in.player = *g_playerBody;
						in.follower = *g_followerBody;
						plan = g_highFive.GetPlan(in);
					}
				}
				const bool close = plan.valid && hf::Length(plan.beside - plan.start) < 650.0f;
				clear = close && IsClear(player, plan);
			}
		} else {
			clear = false;
			recheck = 0.0f;
		}
		in.pathClear = clear;

		// How fast each of them is really moving, whatever their AI or animations claim.
		static RE::FormID speedOf = 0;
		static hf::Vec3   followerLast, playerLast;
		static float      followerSpeed = 0.0f, playerSpeed = 0.0f;
		const auto        flatSpeed = [&](const hf::Vec3& now, hf::Vec3& last, float& speed) {
			auto step = now - last;
			step.z = 0;
			last = now;
			speed += (hf::Length(step) / dt - speed) * std::min(1.0f, dt * 15.0f);
		};
		flatSpeed(From(player->GetPosition()), playerLast, playerSpeed);
		if (follower) {
			if (speedOf != follower->GetFormID()) {
				speedOf = follower->GetFormID();
				followerLast = From(follower->GetPosition());
				followerSpeed = follower->IsMoving() ? 200.0f : 0.0f;
			}
			flatSpeed(From(follower->GetPosition()), followerLast, followerSpeed);
		} else {
			speedOf = 0;
		}
		in.followerStill = followerSpeed < 40.0f;

		hf::Event event;
		hf::Vec3  spot;
		bool      steer = false;
		bool      mayTurn = false;
		bool      hold = false;
		bool      come = false;
		bool      byPlayer = false;
		float     passing = 0.0f;
		{
			const std::scoped_lock l(g_lock);
			in.playerFree = in.playerFree && g_playerBody;
			in.followerFree = follower && g_followerBody && !Blocker(follower.get());
			if (g_playerBody)
				in.player = *g_playerBody;
			if (g_followerBody)
				in.follower = *g_followerBody;
			event = g_highFive.Update(in);
			phase = g_highFive.GetPhase();
			spot = g_highFive.player.out.goal.point;
			steer = g_highFive.Steering();
			mayTurn = g_highFive.FollowerMayTurn(in);
			hold = g_highFive.HoldFollower();
			come = g_highFive.ComeOver();
			byPlayer = g_highFive.ByPlayer();
			passing = g_highFive.PassingSpeed();
			g_steerDir = g_highFive.SteerDirection();
			g_steerPace = g_highFive.SteerPace();
		}

		// Ask the follower to stand still, again each time the AI sets off. Nothing is stored on the actor, so
		// there is nothing to undo or to end up in a save.
		static RE::ActorHandle held;
		if (come && follower) {
			held = follower->GetHandle();
			g_walkOver.Update(follower.get(), player, followerSpeed, dt);
		} else {
			WalkOver::Stop();
		}
		// A game saved while the follower was on the way over still has them coming. Call that off.
		if (const RE::FormID id = g_releaseID) {
			if (const auto actor = RE::TESForm::LookupByID<RE::Actor>(id); actor && actor->Is3DLoaded()) {
				g_releaseID = 0;
				log::info("This game was saved while a follower was coming over. Letting them go");
				WalkOver::Clear(actor);
			}
		}
		if (hold && follower) {
			held = follower->GetHandle();
			if (follower->IsMoving() || followerSpeed > 15.0f)
				follower->StopMoving(dt);
		} else if (!hold && !come && held) {
			if (const auto actor = held.get())
				actor->EvaluatePackage();
			held.reset();
		}

		static float    steerSeconds = 0.0f;
		static float    steerWalked = 0.0f, steerAlong = 0.0f;  // distance covered, and how much of it was where we aimed
		static hf::Vec3 steerLast, steerPrevious, followerFrom;
		static float    tiltLast = 0.0f, tiltJump = 0.0f;  // biggest up or down camera move in one frame
		static float    followerAngle = 0.0f;
		if (steer)
			AimStick();
		if (steer && !g_steering) {
			if (const auto controls = RE::PlayerControls::GetSingleton())
				g_wasRunning = controls->data.running;
			player->GetPlayerFlags().isSprinting = false;
			steerSeconds = 0.0f;
			steerWalked = steerAlong = 0.0f;
			tiltLast = CameraTilt();
			tiltJump = 0.0f;
			steerLast = From(player->GetPosition());
			steerPrevious = g_steerDir;
			if (follower) {
				followerFrom = From(follower->GetPosition());
				followerAngle = follower->GetAngleZ();
			}
			const auto camera = RE::PlayerCamera::GetSingleton();
			const auto forward = CameraForward().value_or(hf::Vec3{});
			const float yaw = camera ? camera->GetRuntimeData2().yaw : 0.0f;
			log::info("Guided walk started. Camera faces ({:.2f}, {:.2f}), its yaw says ({:.2f}, {:.2f}), walking toward ({:.2f}, {:.2f})",
				forward.x, forward.y, std::sin(yaw), std::cos(yaw), g_steerDir.x, g_steerDir.y);
			log::info("Speeds at the start: player {:.0f}, follower {:.0f}", playerSpeed, followerSpeed);
			g_steering = true;
		} else if (!steer && g_steering) {
			ReleaseControls();
			log::info("Guided walk ended after {:.1f}s. Walked {:.0f} units at {:.0f} per second, {:.0f}% in the steered direction", steerSeconds,
				steerWalked, steerWalked / std::max(steerSeconds, 0.01f), 100.0f * steerAlong / std::max(steerWalked, 1.0f));
			log::info("Largest camera tilt in one frame: {:.1f} degrees", std::max(tiltJump, std::fabs(CameraTilt() - tiltLast)));
			if (follower)
				log::info("Meanwhile the follower turned {:.0f} degrees and moved {:.0f} units",
					std::fabs(std::remainder(follower->GetAngleZ() - followerAngle, 6.2831853f)) * 57.29578f, hf::Length(From(follower->GetPosition()) - followerFrom));
		}
		if (steer) {
			steerSeconds += dt;
			const float tilt = CameraTilt();
			tiltJump = std::max(tiltJump, std::fabs(tilt - tiltLast));
			tiltLast = tilt;
			if (const auto controls = RE::PlayerControls::GetSingleton())
				controls->data.running = false;
			const auto here = From(player->GetPosition());
			auto       step = here - steerLast;
			step.z = 0;
			steerWalked += hf::Length(step);
			steerAlong += hf::Dot(step, steerPrevious);
			steerLast = here;
			steerPrevious = g_steerDir;
		}
		g_awake = phase != hf::Phase::kIdle;
		if (phase == hf::Phase::kIdle) {
			g_followerID = 0;
			testing = false;
			waited = 0.0f;
			lastWhy.clear();
			const std::scoped_lock l(g_lock);
			g_playerBody.reset();
			g_followerBody.reset();
		}

		// One frame after contact, record whether the arm obeyed.
		if (checkPlayer) {
			checkPlayer = false;
			LogHandError("Player", player, playerGoal);
		}

		if (follower && phase >= hf::Phase::kOffer)
			FacePlayer(follower.get(), player, mayTurn, in.dt);
		else
			g_turner.Reset();

		switch (event) {
		case hf::Event::kOffered:
			g_playerPoses = g_followerPoses = 0;
			Say(byPlayer ? "You raise a hand." : "Your follower holds out a hand.");
			log::info("Follower speed as the hand goes up: {:.0f}", followerSpeed);
			break;
		case hf::Event::kContact:
			checkPlayer = true;
			Say("High five!");
			log::info("Speeds at the smack: player {:.0f}, follower {:.0f}", playerSpeed, followerSpeed);
			log::info("Passing at {:.0f}", passing);
			if (g_config.cameraShake > 0.0f)
				RE::ShakeCamera(g_config.cameraShake * (passing > 300.0f ? 1.5f : 1.0f), { spot.x, spot.y, spot.z }, 0.15f);
			if (!g_config.sound.empty())
				RE::PlaySound(g_config.sound.c_str());
			else
				clap::Play(static_cast<unsigned>(random()));
			break;
		case hf::Event::kMissed:
			Say("Missed!");
			log::info("Speeds at the miss: player {:.0f}, follower {:.0f}", playerSpeed, followerSpeed);
			break;
		case hf::Event::kIgnored:
			Say(byPlayer ? "Nobody came." : "You left them hanging.");
			break;
		case hf::Event::kNone:
			break;
		}
	}

	// ------------------------------------------------------------ hooks

	struct PlayerHooks
	{
		static void Update(RE::PlayerCharacter* self, float dt)
		{
			Tick(self, dt);
			update(self, dt);
			if (g_awake && g_config.applyStage >= 1)
				PoseActor(self, true);
		}
		static void UpdateAnimation(RE::PlayerCharacter* self, float dt)
		{
			updateAnimation(self, dt);
			if (g_awake && g_config.applyStage != 1)
				PoseActor(self, true);
		}
		static inline REL::Relocation<decltype(Update)>          update;
		static inline REL::Relocation<decltype(UpdateAnimation)> updateAnimation;
	};

	struct NpcHooks
	{
		static bool IsOurs(const RE::Character* self) { return g_awake && self->GetFormID() == g_followerID; }

		static void Update(RE::Character* self, float dt)
		{
			update(self, dt);
			if (g_config.applyStage >= 1 && IsOurs(self))
				PoseActor(self, false);
		}
		static void UpdateAnimation(RE::Character* self, float dt)
		{
			updateAnimation(self, dt);
			if (g_config.applyStage != 1 && IsOurs(self))
				PoseActor(self, false);
		}
		static inline REL::Relocation<decltype(Update)>          update;
		static inline REL::Relocation<decltype(UpdateAnimation)> updateAnimation;
	};

	void InstallHooks()
	{
		// Slots for SE and AE, which includes 1.6.1170.
		constexpr std::size_t kUpdateAnimation = 0x7D;
		constexpr std::size_t kUpdate = 0xAD;

		REL::Relocation<std::uintptr_t> player{ RE::VTABLE_PlayerCharacter[0] };
		PlayerHooks::update = player.write_vfunc(kUpdate, PlayerHooks::Update);
		PlayerHooks::updateAnimation = player.write_vfunc(kUpdateAnimation, PlayerHooks::UpdateAnimation);

		REL::Relocation<std::uintptr_t> npc{ RE::VTABLE_Character[0] };
		NpcHooks::update = npc.write_vfunc(kUpdate, NpcHooks::Update);
		NpcHooks::updateAnimation = npc.write_vfunc(kUpdateAnimation, NpcHooks::UpdateAnimation);
		log::info("Hooks installed");
	}

	// SKSE's numbering, which keeps keyboard, mouse and gamepad apart. 0 = not a button.
	std::uint32_t KeyCode(const RE::ButtonEvent* button)
	{
		const auto id = button->GetIDCode();
		switch (button->GetDevice()) {
		case RE::INPUT_DEVICE::kKeyboard:
			return id < 256 ? id : 0;
		case RE::INPUT_DEVICE::kMouse:
			return SKSE::InputMap::kMacro_MouseButtonOffset + id;
		case RE::INPUT_DEVICE::kGamepad:
			{
				const auto key = SKSE::InputMap::GamepadMaskToKeycode(id);
				return key < SKSE::InputMap::kMaxMacros ? key : 0;
			}
		default:
			return 0;
		}
	}

	// While the menu waits for a new key, takes the next press. Returns true if it used the event.
	bool CaptureKey(RE::InputEvent* event)
	{
		const int  which = g_capture;
		const auto button = event ? event->AsButtonEvent() : nullptr;
		if (!which || !button || !button->IsDown())
			return false;
		const auto key = KeyCode(button);
		// Left and right click stay free, they work the menu.
		if (key == 0 || key == SKSE::InputMap::kMacro_MouseButtonOffset || key == SKSE::InputMap::kMacro_MouseButtonOffset + 1)
			return false;
		constexpr std::uint32_t kEscape = 1;
		if (key != kEscape) {
			auto& mine = which == 1 ? g_config.raiseKey : g_config.followerKey;
			auto& other = which == 1 ? g_config.followerKey : g_config.raiseKey;
			if (other == key)
				other = mine;  // never both on one key
			mine = key;
			g_captured = true;
		}
		g_capture = 0;
		return true;
	}

	class KeySink : public RE::BSTEventSink<RE::InputEvent*>
	{
	public:
		RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* events, RE::BSTEventSource<RE::InputEvent*>*) override
		{
			if (!events || !KeysAllowed())
				return RE::BSEventNotifyControl::kContinue;
			for (auto e = *events; e; e = e->next) {
				const auto button = e->AsButtonEvent();
				const auto key = button && button->IsDown() ? KeyCode(button) : 0;
				if (key != 0 && key == g_config.raiseKey)
					g_called = true;
				else if (key != 0 && key == g_config.followerKey)
					g_forced = true;
			}
			return RE::BSEventNotifyControl::kContinue;
		}
	};

	// ------------------------------------------------------------ settings

	constexpr auto kIniPath = "Data/SKSE/Plugins/FollowerHighFive.ini";
	constexpr auto kClapPath = "Data/SKSE/Plugins/FollowerHighFive";
	bool           g_saveFailed = false;

	void SaveConfig()
	{
		std::string text;
		if (std::ifstream in(kIniPath, std::ios::binary); in)
			text.assign(std::istreambuf_iterator<char>(in), {});
		hf::UpdateIni(text, g_config);
		std::ofstream out(kIniPath, std::ios::binary | std::ios::trunc);
		out << text;
		out.flush();
		g_saveFailed = !out;
		log::info("{}", g_saveFailed ? "Could not save the settings" : "Settings saved");
	}

	void KeyRow(const char* what, int which, std::uint32_t& key)
	{
		const bool waiting = g_capture == which;
		const auto name = key ? SKSE::InputMap::GetKeyName(key) : std::string("none");
		menu::Text(waiting ? std::format("{}: press a key, or Escape to keep {}", what, name).c_str() : std::format("{}: {}", what, name).c_str());
		if (waiting) {
			if (menu::Button(std::format("Cancel##{}", which).c_str()))
				g_capture = 0;
			return;
		}
		if (menu::Button(std::format("Change##{}", which).c_str()))
			g_capture = which;
		menu::SameLine();
		if (menu::Button(std::format("Turn off##{}", which).c_str())) {
			key = 0;
			g_captured = true;
		}
	}

	void __stdcall RenderMenu()
	{
		g_menuDrawn = Milliseconds();
		auto& play = g_config.play;
		bool  changed = g_captured.exchange(false);

		menu::Heading("Keys");
		KeyRow("You raise a hand and a follower comes over", 1, g_config.raiseKey);
		KeyRow("Your follower holds out a hand", 2, g_config.followerKey);

		menu::Heading("After a fight");
		changed |= menu::Slider("Chance of a high five", play.chance, 0.0f, 1.0f, "%.2f");
		changed |= menu::Slider("Shortest fight that counts (seconds)", play.minFightSeconds, 0.0f, 60.0f, "%.0f");
		changed |= menu::Slider("Wait between them (seconds)", play.cooldownSeconds, 0.0f, 600.0f, "%.0f");

		menu::Heading("Feel");
		changed |= menu::Checkbox("Walk me past the follower", play.takeover);
		changed |= menu::Slider("Body movement", play.bodyMotion, 0.0f, 2.0f, "%.1f");
		changed |= menu::Slider("Camera shake", g_config.cameraShake, 0.0f, 1.0f, "%.2f");
		if (menu::Slider("Clap volume", g_config.clapVolume, 0.0f, 1.0f, "%.2f")) {
			clap::Load(kClapPath, g_config.clapVolume);
			clap::Play(0);
			changed = true;
		}

		menu::Heading("General");
		changed |= menu::Checkbox("Mod enabled", play.enabled);
		changed |= menu::Checkbox("Show messages on screen", g_config.messages);
		if (g_saveFailed)
			menu::Text("The settings could not be saved. They will last until you quit.");

		if (changed) {
			{
				const std::scoped_lock l(g_lock);
				g_highFive.cfg = play;
			}
			SaveConfig();
		}
	}

	bool __stdcall MenuInput(void* event) { return CaptureKey(static_cast<RE::InputEvent*>(event)); }

	void LoadConfig()
	{
		std::ifstream file(kIniPath);
		if (file)
			hf::ReadConfig(file, g_config);
		else
			log::warn("FollowerHighFive.ini not found, using defaults");
		g_highFive.cfg = g_config.play;
		const int claps = clap::Load(kClapPath, g_config.clapVolume);
		log::info("{} clap sounds loaded", claps);
	}

	constexpr std::uint32_t kSaveID = 0x46484656;      // "FHFV"
	constexpr std::uint32_t kComingRecord = 0x434F4D45;  // "COME"

	void OnSave(SKSE::SerializationInterface* save)
	{
		if (const RE::FormID id = g_comingID)
			save->WriteRecord(kComingRecord, 1, id);
	}

	void OnLoad(SKSE::SerializationInterface* save)
	{
		std::uint32_t type = 0, version = 0, length = 0;
		while (save->GetNextRecordInfo(type, version, length)) {
			RE::FormID id = 0;
			if (type == kComingRecord && length == sizeof(id) && save->ReadRecordData(id) == sizeof(id) && save->ResolveFormID(id, id))
				g_releaseID = id;
		}
	}

	void OnRevert(SKSE::SerializationInterface*)
	{
		g_comingID = 0;
		g_releaseID = 0;
	}

	void OnMessage(SKSE::MessagingInterface::Message* message)
	{
		switch (message->type) {
		case SKSE::MessagingInterface::kInputLoaded:
			{
				static KeySink sink;
				if (const auto input = RE::BSInputDeviceManager::GetSingleton())
					input->AddEventSink(&sink);
				break;
			}
		case SKSE::MessagingInterface::kDataLoaded:
			log::info("{}", menu::AddPage("Follower High Five/Settings", RenderMenu, MenuInput) ? "Added a page to SKSE Menu Framework" :
			                                                                                     "SKSE Menu Framework not found, settings come from the ini only");
			break;
		case SKSE::MessagingInterface::kPreLoadGame:
		case SKSE::MessagingInterface::kNewGame:
			{
				const std::scoped_lock l(g_lock);
				g_highFive.Reset();
				g_playerBody.reset();
				g_followerBody.reset();
				g_followerID = 0;
				g_awake = false;
				ReleaseControls();
				break;
			}
		default:
			break;
		}
	}
}

SKSE_PLUGIN_LOAD(const SKSE::LoadInterface* a_skse)
{
	SKSE::Init(a_skse, { .trampoline = true, .trampolineSize = 32 });
	if (REL::Module::IsVR()) {
		log::critical("Skyrim VR is not supported");
		return false;
	}
	LoadConfig();
	InstallHooks();
	if (const auto save = SKSE::GetSerializationInterface()) {
		save->SetUniqueID(kSaveID);
		save->SetSaveCallback(OnSave);
		save->SetLoadCallback(OnLoad);
		save->SetRevertCallback(OnRevert);
	}
	return SKSE::GetMessagingInterface()->RegisterListener(OnMessage);
}
