// Follower High Five: connects the logic in HighFive.h to Skyrim.
//
// Each frame:
//   PlayerCharacter::Update  -> runs the state machine and picks where the palms go
//   UpdateAnimation          -> after the game poses an actor, bends the arm on top
//
// Near the follower the player's movement input is replaced for a moment (the guided walk),
// so they line up and pass at a walk. The legs still use the normal walking animation.
#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>

// windows.h arrives through DirectXTK and turns PlaySound into PlaySoundA.
#undef PlaySound

#include "ClapSound.h"
#include "HighFiveConfig.h"

#include <atomic>
#include <format>
#include <fstream>
#include <map>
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
	std::atomic<bool>        g_forced{ false };
	std::atomic<bool>        g_steering{ false };  // the guided walk has the controls
	hf::Vec3                 g_steerDir;           // main thread only
	bool                     g_wasRunning{ true };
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
		static const RE::BSFixedString foreName("NPC R Forearm [RLar]");
		static const RE::BSFixedString handName("NPC R Hand [RHnd]");
		static const RE::BSFixedString indexName("NPC R Finger10 [RF10]");
		static const RE::BSFixedString middleName("NPC R Finger20 [RF20]");
		static const RE::BSFixedString pinkyName("NPC R Finger40 [RF40]");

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
		b.arm.rightHand = true;
		return b;
	}

	// Armour can carry loose copies of these bones, so keep looking until a complete arm turns up.
	std::optional<Bones> FindArmBelow(RE::NiAVObject* from, const char** missing)
	{
		static const RE::BSFixedString upperName("NPC R UpperArm [RUar]");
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
			*missing = root ? "NPC R UpperArm [RUar]" : "the whole skeleton";
		return FindArmBelow(root, missing);
	}

	void OpenHand(const Bones& bones, float weight)
	{
		static const RE::BSFixedString names[4][3] = {
			{ "NPC R Finger10 [RF10]", "NPC R Finger11 [RF11]", "NPC R Finger12 [RF12]" },
			{ "NPC R Finger20 [RF20]", "NPC R Finger21 [RF21]", "NPC R Finger22 [RF22]" },
			{ "NPC R Finger30 [RF30]", "NPC R Finger31 [RF31]", "NPC R Finger32 [RF32]" },
			{ "NPC R Finger40 [RF40]", "NPC R Finger41 [RF41]", "NPC R Finger42 [RF42]" },
		};
		constexpr float fan[4] = { 0.10f, 0.02f, -0.06f, -0.16f };
		const auto      palm = hf::MeasurePalm(bones.arm);
		for (int i = 0; i < 4; ++i) {
			const auto base = FindBelow(bones.hand, names[i][0]);
			const auto mid = FindBelow(base, names[i][1]);
			const auto tip = FindBelow(mid, names[i][2]);
			// Only the usual layout. Anything else keeps its animated fingers.
			if (!tip || base->parent != bones.hand || mid->parent != base || tip->parent != mid)
				continue;
			const auto open = hf::OpenFinger({ From(base->local), From(mid->local), From(tip->local) }, palm, fan[i], weight * 0.92f);
			SetRotation(base, open.base.rot);
			SetRotation(mid, open.mid.rot);
			SetRotation(tip, open.tip.rot);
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

	// Measures the arm for the state machine, then bends it if a high five is under way.
	// again = second pass of the frame, which only acts if something undid the first.
	void PoseActor(RE::Actor* actor, bool isPlayer, bool again)
	{
		static RE::NiMatrix3 written[2][3];
		++(isPlayer ? g_playerPoses : g_followerPoses);
		auto bones = FindArm(actor->Get3D(false));
		if (!bones) {
			const std::scoped_lock l(g_lock);
			(isPlayer ? g_playerBody : g_followerBody).reset();
			return;
		}
		const auto& arm = bones->arm;
		const auto  body = MeasureBody(actor, arm);

		hf::HandPose pose;
		{
			const std::scoped_lock l(g_lock);
			(isPlayer ? g_playerBody : g_followerBody) = body;
			pose = isPlayer ? g_highFive.player : g_highFive.follower;
		}
		if (pose.weight <= 0.0f)
			return;

		auto& mine = written[isPlayer ? 0 : 1];
		if (again && bones->upper->local.rotate == mine[0] && bones->fore->local.rotate == mine[1] && bones->hand->local.rotate == mine[2])
			return;

		const auto solved = hf::SolveArm(arm, pose.goal, pose.weight);
		SetRotation(bones->upper, solved.upper);
		SetRotation(bones->fore, bones->beforeFore.Transpose() * solved.fore);
		SetRotation(bones->hand, bones->beforeHand.Transpose() * solved.hand);
		mine[0] = bones->upper->local.rotate;
		mine[1] = bones->fore->local.rotate;
		mine[2] = bones->hand->local.rotate;

		if (g_config.openHand)
			OpenHand(*bones, pose.weight);

		RE::NiUpdateData update;
		update.time = 0.0f;
		update.flags = RE::NiUpdateData::Flag::kDirty;
		bones->upper->Update(update);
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
				blocker = "skeleton has no usable right arm";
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

	void FacePlayer(RE::Actor* follower, RE::PlayerCharacter* player, float dt)
	{
		if (const auto process = follower->GetActorRuntimeData().currentProcess) {
			auto eyes = player->GetPosition();
			eyes.z += player->GetHeight() * 0.92f;
			process->SetHeadtrackTarget(follower, eyes);
		}
		if (!g_config.turnFollower || follower->IsMoving())
			return;
		const auto to = player->GetPosition() - follower->GetPosition();
		float      diff = std::remainder(std::atan2(to.x, to.y) - follower->GetAngleZ(), 6.2831853f);
		if (std::fabs(diff) > 0.15f)
			follower->SetHeading(follower->GetAngleZ() + std::clamp(diff, -4.0f * dt, 4.0f * dt));
	}

	// How far a hand is from where we put it last frame. Large = another mod or the game moved it.
	void LogHandError(const char* who, RE::Actor* actor, const hf::PalmGoal& goal)
	{
		const auto bones = FindArm(actor->Get3D(false));
		if (!bones)
			return;
		const auto hand = bones->arm.parent * bones->arm.upper * bones->arm.fore * bones->arm.hand;
		const auto palm = hand * hf::MeasurePalm(bones->arm).centre;
		const auto drawn = From(bones->hand->previousWorld) * hf::MeasurePalm(bones->arm).centre;
		log::info("{} palm is {:.1f} units from its target, {:.1f} when last drawn (hook calls: player {}, follower {})",
			who, hf::Length(palm - goal.point), hf::Length(drawn - goal.point), g_playerPoses.load(), g_followerPoses.load());
	}

	// Some mods swallow key events, so the keyboard is also read directly.
	void PollTestKey()
	{
		static bool wasDown = false;
		const auto  input = RE::BSInputDeviceManager::GetSingleton();
		const auto  keyboard = input ? input->GetKeyboard() : nullptr;
		const auto  ui = RE::UI::GetSingleton();
		const auto  controls = RE::ControlMap::GetSingleton();
		if (!g_config.testKey || !keyboard || !ui || !controls)
			return;
		const bool down = keyboard->IsPressed(g_config.testKey);
		if (down && !wasDown && !ui->GameIsPaused() && !ui->IsMenuOpen(RE::Console::MENU_NAME) && controls->GetRuntimeData().textEntryCount == 0)
			g_forced = true;
		wasDown = down;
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

	// Replaces the player's movement input with ours. Looking around still works.
	void ApplySteering()
	{
		const auto controls = RE::PlayerControls::GetSingleton();
		const auto forward = CameraForward();
		if (!controls || !forward)
			return;
		controls->data.moveInputVec.x = hf::Dot(g_steerDir, hf::Cross(*forward, { 0, 0, 1 }));
		controls->data.moveInputVec.y = hf::Dot(g_steerDir, *forward);
		controls->data.running = false;
	}

	void ReleaseControls()
	{
		if (!g_steering.exchange(false))
			return;
		if (const auto controls = RE::PlayerControls::GetSingleton()) {
			controls->data.running = g_wasRunning;
			controls->data.moveInputVec = {};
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
			const auto steps = std::clamp(static_cast<int>(hf::Length(b - a) / 30.0f), 1, 12);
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

	// ------------------------------------------------------------ voice

	// Has the follower say one of the game's own lines of this kind, if their voice has one that fits.
	bool Speak(RE::Actor* follower, RE::PlayerCharacter* player, RE::DIALOGUE_DATA::Subtype kind)
	{
		static std::map<RE::DIALOGUE_DATA::Subtype, std::vector<RE::TESTopic*>> topics;
		if (!g_config.voice)
			return false;
		auto& list = topics[kind];
		if (list.empty()) {
			if (const auto data = RE::TESDataHandler::GetSingleton())
				for (const auto topic : data->GetFormArray<RE::TESTopic>())
					if (topic && topic->data.subtype.get() == kind && topic->numTopicInfos > 0 && topic->topicInfos)
						list.push_back(topic);
			std::ranges::sort(list, [](const auto* a, const auto* b) { return a->GetPriority() > b->GetPriority(); });
		}
		RE::TESTopic* pick = nullptr;
		for (const auto topic : list) {
			if (topic->ownerQuest && !topic->ownerQuest->IsRunning())
				continue;
			for (std::uint32_t i = 0; i < topic->numTopicInfos && !pick; ++i) {
				const auto line = topic->topicInfos[i];
				// Unconditioned lines have no voice check, so there may be no audio for this follower.
				if (line && line->objConditions.head && line->objConditions.IsTrue(follower, player))
					pick = topic;
			}
			if (pick)
				break;
		}
		if (!pick) {
			log::info("No fitting voice line among {} topics", list.size());
			return false;
		}
		const auto vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
		const auto policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
		if (!policy)
			return false;
		const auto handle = policy->GetHandleForObject(static_cast<RE::VMTypeID>(follower->GetFormType()), follower);
		const auto args = RE::MakeFunctionArguments(static_cast<RE::TESTopic*>(pick), static_cast<RE::Actor*>(nullptr), false);
		RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> callback;
		log::info("Voice line from topic {:08X}", pick->GetFormID());
		return vm->DispatchMethodCall(handle, "ObjectReference", "Say", args, callback);
	}

	void Tick(RE::PlayerCharacter* player, float dt)
	{
		static bool        ticked = false;
		static bool        testing = false;   // this attempt came from the test key
		static float       waited = 0.0f;
		static float       offered = 0.0f;
		static bool        checkPlayer = false;
		static bool        afterFight = false;
		static std::string lastWhy;
		static std::mt19937 random{ std::random_device{}() };
		if (dt <= 0.0f)
			return;

		if (!ticked) {
			ticked = true;
			log::info("Running. Test key code is {}", g_config.testKey);
		}
		PollTestKey();
		const bool forced = g_forced.exchange(false);

		hf::Phase phase;
		hf::PalmGoal playerGoal, followerGoal;
		{
			const std::scoped_lock l(g_lock);
			phase = g_highFive.GetPhase();
			playerGoal = g_highFive.player.goal;
			followerGoal = g_highFive.follower.goal;
		}
		if (forced) {
			log::info("Test key pressed");
			if (phase == hf::Phase::kIdle) {
				testing = true;
				waited = 0.0f;
				lastWhy.clear();
			}
		}

		RE::NiPointer<RE::Actor> follower;
		if (phase == hf::Phase::kWaiting) {
			afterFight = !testing;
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
		in.wish = g_steering ? g_steerDir : MoveWish();
		in.roll = std::uniform_real_distribution<float>(0.0f, 1.0f)(random);

		// The ray casts are the only costly part, so only do them up close and ten times a second.
		static bool  clear = false;
		static float recheck = 0.0f;
		recheck -= dt;
		if (phase == hf::Phase::kOffer && g_config.play.takeover && !g_steering) {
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
				const bool close = plan.valid && hf::Length(plan.beside - plan.start) < 350.0f;
				clear = close && IsClear(player, plan);
			}
		} else {
			clear = false;
			recheck = 0.0f;
		}
		in.pathClear = clear;

		hf::Event event;
		hf::Vec3  spot;
		bool      steer = false;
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
			spot = g_highFive.player.goal.point;
			steer = g_highFive.Steering();
			g_steerDir = g_highFive.SteerDirection();
		}

		static float    steerSeconds = 0.0f;
		static hf::Vec3 steerFrom;
		if (steer && !g_steering) {
			if (const auto controls = RE::PlayerControls::GetSingleton())
				g_wasRunning = controls->data.running;
			player->GetPlayerFlags().isSprinting = false;
			steerSeconds = 0.0f;
			steerFrom = From(player->GetPosition());
			const auto camera = RE::PlayerCamera::GetSingleton();
			const auto forward = CameraForward().value_or(hf::Vec3{});
			const float yaw = camera ? camera->GetRuntimeData2().yaw : 0.0f;
			log::info("Guided walk started. Camera faces ({:.2f}, {:.2f}), its yaw says ({:.2f}, {:.2f}), walking toward ({:.2f}, {:.2f})",
				forward.x, forward.y, std::sin(yaw), std::cos(yaw), g_steerDir.x, g_steerDir.y);
			g_steering = true;
		} else if (!steer && g_steering) {
			ReleaseControls();
			log::info("Guided walk ended after {:.1f}s and {:.0f} units", steerSeconds, hf::Length(From(player->GetPosition()) - steerFrom));
		}
		if (steer) {
			steerSeconds += dt;
			ApplySteering();
		}
		g_awake = phase != hf::Phase::kIdle;
		if (phase == hf::Phase::kIdle) {
			g_followerID = 0;
			testing = false;
			afterFight = false;
			waited = 0.0f;
			lastWhy.clear();
			const std::scoped_lock l(g_lock);
			g_playerBody.reset();
			g_followerBody.reset();
		}

		// One second into an offer, and one frame after contact, record whether the arms obeyed.
		if (phase == hf::Phase::kOffer && follower) {
			const float before = offered;
			offered += dt;
			if (before < 1.0f && offered >= 1.0f)
				LogHandError("Follower", follower.get(), followerGoal);
		} else {
			offered = 0.0f;
		}
		if (checkPlayer) {
			checkPlayer = false;
			LogHandError("Player", player, playerGoal);
			if (follower)
				LogHandError("Follower", follower.get(), followerGoal);
		}

		if (follower && (phase == hf::Phase::kOffer || phase == hf::Phase::kSwing))
			FacePlayer(follower.get(), player, in.dt);

		switch (event) {
		case hf::Event::kOffered:
			g_playerPoses = g_followerPoses = 0;
			Say("Your follower holds up a hand.");
			if (follower && !(afterFight && Speak(follower.get(), player, RE::DIALOGUE_DATA::Subtype::kCombatToNormal)))
				Speak(follower.get(), player, RE::DIALOGUE_DATA::Subtype::kHello);
			break;
		case hf::Event::kContact:
			checkPlayer = true;
			Say("High five!");
			if (g_config.cameraShake > 0.0f)
				RE::ShakeCamera(g_config.cameraShake, { spot.x, spot.y, spot.z }, 0.15f);
			if (!g_config.sound.empty())
				RE::PlaySound(g_config.sound.c_str());
			else
				clap::Play(static_cast<unsigned>(random()));
			if (follower)
				Speak(follower.get(), player, RE::DIALOGUE_DATA::Subtype::kAgree);
			break;
		case hf::Event::kMissed:
			Say("Missed!");
			break;
		case hf::Event::kIgnored:
			Say("You left them hanging.");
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
				PoseActor(self, true, g_config.applyStage == 2);
		}
		static void UpdateAnimation(RE::PlayerCharacter* self, float dt)
		{
			updateAnimation(self, dt);
			if (g_awake && g_config.applyStage != 1)
				PoseActor(self, true, false);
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
				PoseActor(self, false, g_config.applyStage == 2);
		}
		static void UpdateAnimation(RE::Character* self, float dt)
		{
			updateAnimation(self, dt);
			if (g_config.applyStage != 1 && IsOurs(self))
				PoseActor(self, false, false);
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

	class KeySink : public RE::BSTEventSink<RE::InputEvent*>
	{
	public:
		RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* events, RE::BSTEventSource<RE::InputEvent*>*) override
		{
			// Runs every frame, after the game has read the movement keys.
			if (g_steering)
				ApplySteering();
			const auto ui = RE::UI::GetSingleton();
			if (!events || !g_config.testKey || !ui || ui->GameIsPaused() || ui->IsMenuOpen(RE::Console::MENU_NAME))
				return RE::BSEventNotifyControl::kContinue;
			for (auto e = *events; e; e = e->next) {
				const auto button = e->AsButtonEvent();
				if (button && button->GetDevice() == RE::INPUT_DEVICE::kKeyboard && button->IsDown() && button->GetIDCode() == g_config.testKey)
					g_forced = true;
			}
			return RE::BSEventNotifyControl::kContinue;
		}
	};

	void LoadConfig()
	{
		std::ifstream file("Data/SKSE/Plugins/FollowerHighFive.ini");
		if (file)
			hf::ReadConfig(file, g_config);
		else
			log::warn("FollowerHighFive.ini not found, using defaults");
		g_highFive.cfg = g_config.play;
		const int claps = clap::Load("Data/SKSE/Plugins/FollowerHighFive", g_config.clapVolume);
		log::info("{} clap sounds loaded", claps);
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
	SKSE::Init(a_skse);
	if (REL::Module::IsVR()) {
		log::critical("Skyrim VR is not supported");
		return false;
	}
	LoadConfig();
	InstallHooks();
	return SKSE::GetMessagingInterface()->RegisterListener(OnMessage);
}
