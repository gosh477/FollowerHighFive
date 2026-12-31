// Follower High Five: connects the logic in HighFive.h to Skyrim.
//
// Each frame:
//   PlayerCharacter::Update  -> runs the state machine and picks where the palms go
//   UpdateAnimation          -> after the game poses an actor, bends the arm on top
//
// Legs, body and movement are never touched, so nobody stops or slides.
#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>

// windows.h arrives through DirectXTK and turns PlaySound into PlaySoundA.
#undef PlaySound

#include "HighFiveConfig.h"

#include <atomic>
#include <fstream>
#include <mutex>
#include <optional>
#include <random>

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
		hf::Arm         arm;
	};

	std::optional<Bones> FindArm(RE::NiAVObject* root)
	{
		static const RE::BSFixedString upperName("NPC R UpperArm [RUar]");
		static const RE::BSFixedString foreName("NPC R Forearm [RLar]");
		static const RE::BSFixedString handName("NPC R Hand [RHnd]");
		static const RE::BSFixedString indexName("NPC R Finger10 [RF10]");
		static const RE::BSFixedString middleName("NPC R Finger20 [RF20]");
		static const RE::BSFixedString pinkyName("NPC R Finger40 [RF40]");

		if (!root)
			return std::nullopt;
		Bones b;
		b.upper = root->GetObjectByName(upperName);
		b.fore = root->GetObjectByName(foreName);
		b.hand = root->GetObjectByName(handName);
		const auto* index = root->GetObjectByName(indexName);
		const auto* middle = root->GetObjectByName(middleName);
		const auto* pinky = root->GetObjectByName(pinkyName);
		if (!b.upper || !b.fore || !b.hand || !index || !middle || !pinky)
			return std::nullopt;  // creature or unusual skeleton
		if (!b.upper->parent || b.fore->parent != b.upper || b.hand->parent != b.fore ||
			index->parent != b.hand || middle->parent != b.hand || pinky->parent != b.hand)
			return std::nullopt;

		b.arm.parent = WorldOf(b.upper->parent);
		b.arm.upper = From(b.upper->local);
		b.arm.fore = From(b.fore->local);
		b.arm.hand = From(b.hand->local);
		b.arm.index = From(index->local.translate);
		b.arm.middle = From(middle->local.translate);
		b.arm.pinky = From(pinky->local.translate);
		b.arm.rightHand = true;
		return b;
	}

	// Measures the arm for the state machine, then bends it if a high five is under way.
	void PoseActor(RE::Actor* actor, bool isPlayer)
	{
		const auto root = actor->Get3D(false);
		auto       bones = FindArm(root);
		if (!bones) {
			const std::scoped_lock l(g_lock);
			(isPlayer ? g_playerBody : g_followerBody).reset();
			return;
		}

		const auto& arm = bones->arm;
		const float angle = actor->GetAngleZ();
		hf::Body    body;
		body.shoulder = (arm.parent * arm.upper).pos;
		body.feet = From(actor->GetPosition());
		body.forward = { std::sin(angle), std::cos(angle), 0.0f };
		body.reach = hf::ArmReach(arm);
		body.palm = hf::Length(hf::MeasurePalm(arm).centre) * arm.parent.scale;

		hf::HandPose pose;
		{
			const std::scoped_lock l(g_lock);
			(isPlayer ? g_playerBody : g_followerBody) = body;
			pose = isPlayer ? g_highFive.player : g_highFive.follower;
		}
		if (pose.weight <= 0.0f)
			return;

		const auto solved = hf::SolveArm(arm, pose.goal, pose.weight);
		SetRotation(bones->upper, solved.upper);
		SetRotation(bones->fore, solved.fore);
		SetRotation(bones->hand, solved.hand);

		RE::NiUpdateData update;
		update.time = 0.0f;
		update.flags = RE::NiUpdateData::Flag::kDirty;
		bones->upper->Update(update);
	}

	// ------------------------------------------------------------ who can high five

	bool IsFree(RE::Actor* actor)
	{
		if (!actor || !actor->Is3DLoaded() || actor->IsDead() || actor->IsInCombat())
			return false;
		const auto state = actor->AsActorState();
		return !state->IsWeaponDrawn() && !state->IsBleedingOut() && !state->IsSwimming() &&
		       !state->IsSneaking() && state->GetSitSleepState() == RE::SIT_SLEEP_STATE::kNormal &&
		       !actor->IsOnMount() && !actor->IsInKillMove() && !actor->IsInRagdollState();
	}

	bool IsPlayerFree(RE::PlayerCharacter* player)
	{
		const auto camera = RE::PlayerCamera::GetSingleton();
		const auto controls = RE::ControlMap::GetSingleton();
		return camera && camera->IsInThirdPerson() && controls && controls->IsMovementControlsEnabled() && IsFree(player);
	}

	RE::NiPointer<RE::Actor> NearestFollower(RE::PlayerCharacter* player)
	{
		RE::NiPointer<RE::Actor> best;
		const auto               lists = RE::ProcessLists::GetSingleton();
		if (!lists)
			return best;
		float bestDistance = g_config.play.offerRange;
		for (const auto& handle : lists->highActorHandles) {
			const auto actor = handle.get();
			if (!actor || !actor->IsPlayerTeammate() || !IsFree(actor.get()) || !FindArm(actor->Get3D(false)))
				continue;
			const float distance = actor->GetPosition().GetDistance(player->GetPosition());
			if (distance < bestDistance) {
				bestDistance = distance;
				best = actor;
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

	void Tick(RE::PlayerCharacter* player, float dt)
	{
		static std::mt19937 random{ std::random_device{}() };
		if (dt <= 0.0f)
			return;

		hf::Phase phase;
		{
			const std::scoped_lock l(g_lock);
			phase = g_highFive.GetPhase();
		}

		RE::NiPointer<RE::Actor> follower;
		if (phase == hf::Phase::kWaiting) {
			follower = NearestFollower(player);
			const RE::FormID id = follower ? follower->GetFormID() : 0;
			if (g_followerID.exchange(id) != id) {
				const std::scoped_lock l(g_lock);
				g_followerBody.reset();  // wait for a fresh measurement
			}
		} else if (phase >= hf::Phase::kOffer) {
			follower.reset(RE::TESForm::LookupByID<RE::Actor>(g_followerID.load()));
		}

		hf::Input in;
		in.dt = std::min(dt, 0.1f);
		in.playerInCombat = player->IsInCombat();
		in.playerFree = IsPlayerFree(player);
		in.force = g_forced.exchange(false);
		in.roll = std::uniform_real_distribution<float>(0.0f, 1.0f)(random);

		hf::Event event;
		hf::Vec3  spot;
		{
			const std::scoped_lock l(g_lock);
			in.playerFree = in.playerFree && g_playerBody;
			in.followerFree = follower && g_followerBody && IsFree(follower.get());
			if (g_playerBody)
				in.player = *g_playerBody;
			if (g_followerBody)
				in.follower = *g_followerBody;
			event = g_highFive.Update(in);
			phase = g_highFive.GetPhase();
			spot = g_highFive.player.goal.point;
		}
		g_awake = phase != hf::Phase::kIdle;
		if (phase == hf::Phase::kIdle)
			g_followerID = 0;

		if (follower && (phase == hf::Phase::kOffer || phase == hf::Phase::kSwing))
			FacePlayer(follower.get(), player, in.dt);

		switch (event) {
		case hf::Event::kOffered:
			Say("Your follower holds up a hand.");
			break;
		case hf::Event::kContact:
			Say("High five!");
			if (g_config.cameraShake > 0.0f)
				RE::ShakeCamera(g_config.cameraShake, { spot.x, spot.y, spot.z }, 0.15f);
			if (!g_config.sound.empty())
				RE::PlaySound(g_config.sound.c_str());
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
			if (g_awake && g_config.applyStage == 1)
				PoseActor(self, true);
		}
		static void UpdateAnimation(RE::PlayerCharacter* self, float dt)
		{
			updateAnimation(self, dt);
			if (g_awake && g_config.applyStage == 0)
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
			if (g_config.applyStage == 1 && IsOurs(self))
				PoseActor(self, false);
		}
		static void UpdateAnimation(RE::Character* self, float dt)
		{
			updateAnimation(self, dt);
			if (g_config.applyStage == 0 && IsOurs(self))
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

	class KeySink : public RE::BSTEventSink<RE::InputEvent*>
	{
	public:
		RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* events, RE::BSTEventSource<RE::InputEvent*>*) override
		{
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
