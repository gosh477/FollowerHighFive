#pragma once
// The high five itself: when to offer, when to swing, and where each palm goes.
// Pure logic with no game types. plugin.cpp feeds it and applies the result.
#include "HighFiveMath.h"

namespace hf
{
	struct Settings
	{
		bool  enabled{ true };
		float minFightSeconds{ 8.0f };
		float chance{ 0.75f };
		float cooldownSeconds{ 120.0f };
		float offerSeconds{ 15.0f };
		float offerRange{ 1000.0f };   // follower only holds a hand up within this distance
		float swingSeconds{ 0.40f };
		float holdSeconds{ 0.07f };
		float followSeconds{ 0.40f };
		float palmHeight{ 14.0f };    // contact height above the shoulders
	};

	enum class Phase
	{
		kIdle,
		kWaiting,  // fight is over, waiting for both to be free (weapons away, on foot...)
		kOffer,    // follower's hand is up
		kSwing,    // player's arm is on its way
		kContact,  // palms are together
		kFollow,   // arms return to normal
	};

	enum class Event
	{
		kNone,
		kOffered,
		kContact,
		kMissed,   // the player swung but went out of reach
		kIgnored,  // the player left them hanging
	};

	struct Body
	{
		Vec3  shoulder;      // right shoulder joint, world
		Vec3  feet;
		Vec3  forward;       // unit, horizontal
		float reach{ 0 };    // shoulder to wrist, arm straight
		float palm{ 0 };     // wrist to palm centre
	};

	struct Input
	{
		float dt{ 0 };
		bool  playerInCombat{ false };
		bool  playerFree{ false };    // able to high five right now
		bool  followerFree{ false };  // a follower exists and is able to
		bool  force{ false };         // test key
		float roll{ 0 };              // random 0..1
		Body  player, follower;
	};

	struct HandPose
	{
		float    weight{ 0 };  // 0 = pure animation, 1 = pure IK
		PalmGoal goal;
	};

	class HighFive
	{
	public:
		Settings cfg;
		HandPose player, follower;

		Phase GetPhase() const { return phase; }
		bool  Active() const { return phase >= Phase::kOffer; }
		// True while the current follower must not be swapped for another one.
		bool  LockedOn() const { return Active(); }

		void Reset()
		{
			phase = Phase::kIdle;
			timer = fight = calm = 0;
			player.weight = follower.weight = 0;
		}

		Event Update(const Input& in)
		{
			timer += in.dt;
			cooldown = std::max(0.0f, cooldown - in.dt);
			const bool fightEnded = TrackFight(in);

			if (!cfg.enabled) {
				Reset();
				return Event::kNone;
			}
			if (Active() && phase != Phase::kFollow && (in.playerInCombat || !in.playerFree || !in.followerFree)) {
				Release();
				return Event::kNone;
			}

			switch (phase) {
			case Phase::kIdle:
				if (in.force || (fightEnded && cooldown <= 0.0f && in.roll < cfg.chance))
					Enter(Phase::kWaiting);
				return Event::kNone;

			case Phase::kWaiting:
				if (in.playerInCombat || timer > 25.0f) {
					Enter(Phase::kIdle);
				} else if (in.playerFree && in.followerFree && Distance(in) < cfg.offerRange) {
					Enter(Phase::kOffer);
					touched = false;
					closing = 0;
					prevGap = ShoulderGap(in);
					return Event::kOffered;
				}
				return Event::kNone;

			case Phase::kOffer:
				return UpdateOffer(in);
			case Phase::kSwing:
				return UpdateSwing(in);

			case Phase::kContact:
				Aim(in);
				contact = Contact(in);
				SetGoals(contact, contact);
				if (timer >= cfg.holdSeconds || !CanTouch(in))
					Release();
				return Event::kNone;

			case Phase::kFollow:
				UpdateFollow(in);
				return Event::kNone;
			}
			return Event::kNone;
		}

	private:
		Phase phase{ Phase::kIdle };
		float timer{ 0 }, fight{ 0 }, calm{ 0 }, cooldown{ 0 };
		float prevGap{ 0 }, closing{ 0 };
		float startPlayer{ 0 }, startFollower{ 0 };
		bool  fighting{ false }, touched{ false };
		Vec3  toFollower{ 0, 1, 0 };  // horizontal, player to follower
		Vec3  contact, offerPoint, windup;
		Vec3  playerOffset, followerOffset;  // hand relative to own shoulder when released

		void Enter(Phase p)
		{
			phase = p;
			timer = 0;
		}

		bool TrackFight(const Input& in)
		{
			if (in.playerInCombat) {
				fight = fighting ? fight + in.dt : 0.0f;
				fighting = true;
				calm = 0;
				return false;
			}
			if (!fighting)
				return false;
			calm += in.dt;
			if (calm < 1.5f)  // combat state flickers, so wait for it to settle
				return false;
			fighting = false;
			return fight >= cfg.minFightSeconds;
		}

		static float Distance(const Input& in)
		{
			Vec3 d = in.follower.feet - in.player.feet;
			return Length(d);
		}
		static float ShoulderGap(const Input& in)
		{
			Vec3 d = in.follower.shoulder - in.player.shoulder;
			d.z = 0;
			return Length(d);
		}

		void Aim(const Input& in)
		{
			Vec3 d = in.follower.shoulder - in.player.shoulder;
			d.z = 0;
			// Keep the old direction when almost on top of each other, so the palms don't spin.
			if (Length(d) > 12.0f)
				toFollower = Normalize(d);
		}

		Vec3 Contact(const Input& in) const
		{
			Vec3 c = (in.player.shoulder + in.follower.shoulder) * 0.5f;
			c.z += cfg.palmHeight;
			return c;
		}

		// Can both arms get a palm to the shared point?
		bool CanTouch(const Input& in) const
		{
			const Vec3 c = Contact(in);
			auto       ok = [&](const Body& b) {
				const Vec3 wrist = c - Vec3{ 0, 0, b.palm };
				return Length(wrist - b.shoulder) < b.reach * 0.97f;
			};
			return ok(in.player) && ok(in.follower);
		}

		// Largest horizontal shoulder gap at which the palms can still meet.
		float TouchGap(const Input& in) const
		{
			const float r = std::min(in.player.reach, in.follower.reach) * 0.97f;
			const float dz = std::fabs(in.player.shoulder.z - in.follower.shoulder.z) * 0.5f +
			                 std::fabs(cfg.palmHeight - in.player.palm);
			return 2.0f * std::sqrt(std::max(0.0f, r * r - dz * dz));
		}

		void SetGoals(const Vec3& playerPalm, const Vec3& followerPalm)
		{
			const Vec3 up{ 0, 0, 1 };
			const Vec3 right = Cross(toFollower, up);  // player's right
			player.goal = { playerPalm, toFollower, up, Vec3{ 0, 0, -1 } + right * 0.6f - toFollower * 0.2f };
			follower.goal = { followerPalm, -toFollower, up, Vec3{ 0, 0, -1 } - right * 0.6f + toFollower * 0.2f };
		}

		Vec3 OfferPoint(const Input& in) const
		{
			const Vec3 theirRight = Cross(-toFollower, { 0, 0, 1 });
			return in.follower.shoulder - toFollower * (in.follower.reach * 0.55f) + theirRight * 5.0f + Vec3{ 0, 0, cfg.palmHeight + 4.0f };
		}

		Event UpdateOffer(const Input& in)
		{
			Aim(in);
			offerPoint = OfferPoint(in);
			SetGoals(offerPoint, offerPoint);

			const bool inRange = Distance(in) < cfg.offerRange;
			const bool leaving = timer > cfg.offerSeconds || !inRange;
			follower.weight = std::clamp(follower.weight + (leaving ? -in.dt / 0.5f : in.dt / 0.35f), 0.0f, 1.0f);
			player.weight = 0;
			if (leaving && follower.weight <= 0.0f && timer > cfg.offerSeconds) {
				cooldown = cfg.cooldownSeconds * 0.5f;
				Enter(Phase::kIdle);
				return Event::kIgnored;
			}

			const float gap = ShoulderGap(in);
			if (in.dt > 0.0f)
				closing += ((prevGap - gap) / in.dt - closing) * std::min(1.0f, in.dt * 12.0f);
			prevGap = gap;

			// Start early in proportion to speed, so the palms meet as the player arrives.
			const float lead = std::max(0.0f, closing) * cfg.swingSeconds;
			const bool  facing = Dot(in.player.forward, toFollower) > 0.35f;
			const bool  level = std::fabs(in.player.feet.z - in.follower.feet.z) < 40.0f;
			if (!leaving && follower.weight > 0.6f && facing && level && gap < TouchGap(in) * 0.95f + lead) {
				touched = false;
				Enter(Phase::kSwing);
			}
			return Event::kNone;
		}

		Event UpdateSwing(const Input& in)
		{
			Aim(in);
			contact = Contact(in);
			offerPoint = OfferPoint(in);

			const float t = Clamp01(timer / cfg.swingSeconds);
			// The player's hand comes up beside the head, then drives forward.
			windup = in.player.shoulder - toFollower * 2.0f + Cross(toFollower, { 0, 0, 1 }) * 8.0f + Vec3{ 0, 0, cfg.palmHeight + 14.0f };
			// Ease in, so the hands are fastest at the moment of impact.
			const float drive = t * t;
			SetGoals(Lerp(windup, contact, drive), Lerp(offerPoint, contact, drive));
			player.weight = Smooth(t / 0.6f);
			follower.weight = std::min(1.0f, follower.weight + in.dt / 0.2f);

			if (t >= 1.0f && CanTouch(in)) {
				touched = true;
				cooldown = cfg.cooldownSeconds;
				SetGoals(contact, contact);
				player.weight = follower.weight = 1.0f;
				Enter(Phase::kContact);
				return Event::kContact;
			}
			if (timer > cfg.swingSeconds + 0.35f) {
				Release();
				cooldown = cfg.cooldownSeconds * 0.25f;
				return Event::kMissed;
			}
			return Event::kNone;
		}

		void Release()
		{
			startPlayer = player.weight;
			startFollower = follower.weight;
			released = false;
			Enter(Phase::kFollow);
		}

		bool released{ false };

		void UpdateFollow(const Input& in)
		{
			// Hands keep some momentum past each other while blending back to the animation.
			if (!released) {
				playerOffset = player.goal.point - in.player.shoulder;
				followerOffset = follower.goal.point - in.follower.shoulder;
				released = true;
			}
			const float t = Clamp01(timer / cfg.followSeconds);
			const Vec3  fall{ 0, 0, touched ? -16.0f * t : -8.0f * t };
			const Vec3  push = toFollower * (touched ? 8.0f * t : 0.0f);
			SetGoals(in.player.shoulder + playerOffset + fall + push, in.follower.shoulder + followerOffset + fall - push);
			player.weight = startPlayer * (1.0f - Smooth(t));
			follower.weight = startFollower * (1.0f - Smooth(t));
			if (t >= 1.0f)
				Enter(Phase::kIdle);
		}
	};
}
