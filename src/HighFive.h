#pragma once
// The high five itself: when to offer, when to swing, and where each palm goes.
// Pure logic with no game types. plugin.cpp feeds it and applies the result.
#include "Motion.h"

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
		float swingSeconds{ 0.42f };  // pull back plus smack
		float holdSeconds{ 0.07f };
		float followSeconds{ 0.80f }; // sweep across the body, pause, relax
		float palmHeight{ -2.0f };    // contact height above the shoulders
		float bodyMotion{ 1.0f };     // how much the upper body joins in

		// Guided walk: the game steers the player past the follower, like DD2.
		bool  takeover{ true };
		float leadFeet{ 5.0f };       // takes over this far before the hands meet, further when running
		float exitFeet{ 3.0f };       // lets go this far past the follower
		float laneOffset{ 58.0f };    // sideways gap between the two bodies when passing
	};

	constexpr float kFoot = 21.33f;  // game units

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
		kIgnored,  // the player left them hanging, or nobody took the player's raised hand
	};

	struct Body
	{
		Vec3  shoulder;      // left shoulder joint, world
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
		bool  followerStill{ true };  // standing, or as good as
		bool  force{ false };         // key: the follower holds out a hand
		bool  call{ false };          // key: the player raises a hand, or lowers it again
		float roll{ 0 };              // random 0..1
		bool  pathClear{ false };     // the walk in GetPlan() has ground under it and nothing in the way
		Vec3  wish;                   // world direction the player is pushing, zero if none
		Body  player, follower;
	};

	struct Plan
	{
		bool valid{ false };
		Vec3 start, beside, exit;  // feet positions
	};

	// Turns the follower to face the player before the high five. Ignores small angles, and eases in and
	// out, because a body that keeps pivoting to track someone looks like a statue on a turntable.
	class Turner
	{
	public:
		// Returns how far to turn this frame. allowed = false brings any turn to a gentle stop.
		float Step(float diff, bool allowed, float dt)
		{
			if (!turning && std::fabs(diff) > 0.45f)
				turning = true;
			if (!allowed || std::fabs(diff) < 0.05f)
				turning = false;
			const float want = turning ? std::clamp(diff * 3.0f, -2.2f, 2.2f) : 0.0f;
			speed += std::clamp(want - speed, -9.0f * dt, 9.0f * dt);
			return speed * dt;
		}
		void Reset() { *this = {}; }

	private:
		float speed{ 0 };
		bool  turning{ false };
	};

	class HighFive
	{
	public:
		Settings  cfg;
		Performer player, follower;

		Phase GetPhase() const { return phase; }
		bool  Active() const { return phase >= Phase::kOffer; }
		// True while the current follower must not be swapped for another one.
		bool  LockedOn() const { return Active(); }

		bool Steering() const { return steering; }
		// The follower has to stand still from just before the hand goes up until the player is past. One who
		// is still running when the hands should meet is the main cause of a miss.
		bool HoldFollower() const
		{
			if (phase == Phase::kWaiting)
				return settling > 0.0f;
			if (byPlayer)
				return Active() && arrived && phase != Phase::kFollow;
			return Active() && (phase != Phase::kFollow || steering || !relaxing);
		}
		// True when the player started it, so the follower is the one who comes over.
		bool ByPlayer() const { return byPlayer; }
		bool ComeOver() const { return byPlayer && !arrived && !lowering && (phase == Phase::kOffer || phase == Phase::kSwing); }
		// How fast the two were passing each other at the smack.
		float PassingSpeed() const { return passing; }

		// The follower only turns while the player is still walking up. After that the feet stay planted.
		bool FollowerMayTurn(const Input& in) const
		{
			if (byPlayer)
				return arrived && phase == Phase::kOffer;
			return phase == Phase::kOffer && Length(Flat(in.follower.feet - in.player.feet)) > 170.0f;
		}
		Vec3 SteerDirection() const { return steerDir; }
		// Eases off around the smack, so it lands as a moment instead of a drive-by.
		float SteerPace() const { return phase == Phase::kContact || (phase == Phase::kFollow && touched && timer < 0.2f) ? 0.65f : 1.0f; }

		// The walk that would be used if the takeover began right now.
		Plan GetPlan(const Input& in) const
		{
			Plan p;
			const Vec3 dir = Flat(in.follower.feet - in.player.feet);
			if (phase != Phase::kOffer || byPlayer || Length(dir) < 1.0f)
				return p;
			const Vec3 d = Normalize(dir);
			p.valid = true;
			p.start = in.player.feet;
			p.beside = in.follower.feet + Cross(d, { 0, 0, 1 }) * cfg.laneOffset;
			p.exit = p.beside + d * (cfg.exitFeet * kFoot + 25.0f);
			return p;
		}

		void Reset()
		{
			steering = byPlayer = arrived = lowering = false;
			phase = Phase::kIdle;
			timer = fight = calm = settling = 0;
			player.Reset();
			follower.Reset();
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
			UpdateSteering(in);
			if (Active()) {
				player.Begin(in.player.shoulder, in.player.forward, in.player.reach, in.dt);
				follower.Begin(in.follower.shoulder, in.follower.forward, in.follower.reach, in.dt);
			}
			if (Active() && phase != Phase::kFollow && (in.playerInCombat || !in.playerFree || !in.followerFree)) {
				Release();
				return Event::kNone;
			}

			switch (phase) {
			case Phase::kIdle:
				if (in.call || in.force || (fightEnded && cooldown <= 0.0f && in.roll < cfg.chance)) {
					byPlayer = in.call;
					Enter(Phase::kWaiting);
				}
				return Event::kNone;

			case Phase::kWaiting:
				if (in.playerInCombat || timer > (byPlayer ? 3.0f : 25.0f)) {
					Enter(Phase::kIdle);
				} else if (in.playerFree && in.followerFree && Distance(in) < cfg.offerRange) {
					// Let them come to a stop first, but don't wait forever.
					settling += in.dt;
					if (!byPlayer && !in.followerStill && settling < 1.2f)
						return Event::kNone;
					Enter(Phase::kOffer);
					touched = false;
					closing = passing = 0;
					arrived = lowering = false;
					clock = 0;
					vary = 0.92f + 0.16f * in.roll;
					player.Reset();
					follower.Reset();
					prevGap = ShoulderGap(in);
					prevOffset = Flat(in.player.feet - in.follower.feet);
					return Event::kOffered;
				} else {
					settling = 0;
				}
				return Event::kNone;

			case Phase::kOffer:
				return byPlayer ? UpdateCall(in) : UpdateOffer(in);
			case Phase::kSwing:
				return UpdateSwing(in);

			case Phase::kContact:
				Aim(in);
				contact = Contact(in);
				player.Touch(contact, toFollower);
				follower.Touch(contact, -toFollower);
				MoveBodies(SmackBody(), SmackBody(), 20.0f, in.dt);
				// At a sprint the palms only brush past each other.
				if (timer >= cfg.holdSeconds * (finish == Finish::kTorn ? 0.35f : 1.0f) || !CanTouch(in))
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
		float settling{ 0 };    // how long the follower has been asked to stand still
		float clock{ 0 };       // time since the hand went up
		float whip{ -1 };       // seconds into the final swing, negative while pulling back
		float vary{ 1 };        // small random difference between high fives
		bool  relaxing{ false };
		bool  byPlayer{ false }, arrived{ false }, lowering{ false };
		float passing{ 0 };
		Vec3  prevOffset;
		Finish finish{ Finish::kAcross };
		bool  fighting{ false }, touched{ false };
		Vec3  toFollower{ 0, 1, 0 };  // horizontal, player to follower
		Vec3  contact;

		bool  steering{ false };
		Vec3  steerDir{ 0, 1, 0 }, laneDir{ 0, 1, 0 };
		float steerTime{ 0 }, bestAlong{ 0 }, stuckTime{ 0 };

		static Vec3 Flat(Vec3 v)
		{
			v.z = 0;
			return v;
		}

		// How far the player still has to walk to be level with the follower.
		static float Ahead(const Input& in, const Vec3& dir) { return Dot(Flat(in.follower.feet - in.player.feet), dir); }

		void StartSteering(const Input& in)
		{
			steering = true;
			steerTime = stuckTime = 0;
			laneDir = Normalize(Flat(in.follower.feet - in.player.feet), toFollower);
			bestAlong = -Ahead(in, laneDir);
			UpdateSteering(in);
		}

		void UpdateSteering(const Input& in)
		{
			if (!steering)
				return;
			steerTime += in.dt;
			const float along = -Ahead(in, laneDir);
			if (along > bestAlong + 2.0f) {
				bestAlong = along;
				stuckTime = 0;
			} else {
				stuckTime += in.dt;
			}
			// Always give control back: done, interrupted, blocked, being carried the wrong way, or simply too slow.
			if (along > cfg.exitFeet * kFoot || !in.playerFree || !in.followerFree || in.playerInCombat || stuckTime > 0.8f || along < bestAlong - 15.0f || steerTime > 10.0f) {
				steering = false;
				return;
			}
			// Aim at a spot on the passing lane a little way ahead.
			// The follower ends up on the player's left, since these are left hands.
			const Vec3 lane = in.follower.feet + Cross(laneDir, { 0, 0, 1 }) * cfg.laneOffset;
			steerDir = Normalize(Flat(lane + laneDir * (along + 45.0f) - in.player.feet), laneDir);
		}

		void Enter(Phase p)
		{
			phase = p;
			timer = 0;
			settling = 0;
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

		// Fraction of full stretch to meet at, so elbows stay bent.
		static constexpr float kComfort = 0.8f;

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
			// The wrists need some distance from the shoulders or the arms would fold up on themselves.
			// Shoulder to shoulder there is none in front, so meet a little lower (or higher) instead.
			const float half = ShoulderGap(in) * 0.5f;
			const float room = std::max(in.player.reach, in.follower.reach) * 0.5f;
			const float needed = std::sqrt(std::max(0.0f, room * room - half * half));
			const float wrist = cfg.palmHeight - in.player.palm;
			c.z += in.player.palm + (wrist < 0.0f ? std::min(wrist, -needed) : std::max(wrist, needed));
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

		void MoveBodies(const BodyPose& forPlayer, const BodyPose& forFollower, float stiffness, float dt)
		{
			player.MoveBody(forPlayer * (cfg.bodyMotion * vary), stiffness, dt);
			follower.MoveBody(forFollower * (cfg.bodyMotion * (2.0f - vary)), stiffness, dt);
		}

		float PullSeconds() const { return cfg.swingSeconds * 0.62f; }
		float WhipSeconds() const { return cfg.swingSeconds * 0.38f; }

		// Seconds until the player is close enough for the hands to meet comfortably.
		float TimeToMeet(const Input& in) const
		{
			const float extra = ShoulderGap(in) - TouchGap(in) * kComfort;
			if (extra <= 0.0f)
				return 0.0f;
			return closing > 15.0f ? extra / closing : 99.0f;
		}

		void TrackSpeed(const Input& in)
		{
			const float gap = ShoulderGap(in);
			if (in.dt > 0.0f)
				closing += ((prevGap - gap) / in.dt - closing) * std::min(1.0f, in.dt * 12.0f);
			prevGap = gap;
			const Vec3 offset = Flat(in.player.feet - in.follower.feet);
			if (in.dt > 0.0f)
				passing += (Length(offset - prevOffset) / in.dt - passing) * std::min(1.0f, in.dt * 15.0f);
			prevOffset = offset;
		}

		BodyPose SmackBody() const { return finish == Finish::kTorn ? keys::kFastSmack : keys::kSmack; }

		// Near enough to stop walking over, allowing for the step or two it takes to stop.
		bool CloseEnough(const Input& in) const
		{
			const float glide = std::max(0.0f, closing) * 0.15f;
			return ShoulderGap(in) - glide * 0.5f < TouchGap(in) * 0.85f || Distance(in) - glide < 58.0f;
		}

		// The player's hand is up and the follower is on the way over.
		Event UpdateCall(const Input& in)
		{
			Aim(in);
			TrackSpeed(in);
			clock += in.dt;
			lowering = lowering || timer > cfg.offerSeconds || Distance(in) > cfg.offerRange * 1.3f || (in.call && timer > 0.5f);

			// Stop within easy reach. Set off again if the player wanders away.
			const float gap = ShoulderGap(in);
			if (CloseEnough(in))
				arrived = true;
			else if (gap > TouchGap(in) + 45.0f)
				arrived = false;

			const float meet = TimeToMeet(in);
			const bool  close = !lowering && (meet < 0.9f || gap < 150.0f);
			player.Call(clock);
			player.RaiseWeight(lowering ? -in.dt / 0.4f : in.dt / 0.3f);
			follower.Call(clock + 2.0f);
			follower.RaiseWeight(close ? in.dt / 0.3f : -in.dt / 0.4f);
			MoveBodies(lowering ? BodyPose{} : keys::kCall.body, close ? keys::kCall.body : BodyPose{}, 8.0f, in.dt);
			if (lowering && player.out.weight <= 0.0f) {
				const bool gaveUp = timer > cfg.offerSeconds;
				EndAll();
				return gaveUp ? Event::kIgnored : Event::kNone;
			}

			const bool facing = Dot(in.player.forward, toFollower) > 0.2f && Dot(in.follower.forward, -toFollower) > 0.2f;
			const bool level = std::fabs(in.player.feet.z - in.follower.feet.z) < 40.0f;
			if (!lowering && facing && level && player.out.weight > 0.6f && follower.out.weight > 0.3f && gap < TouchGap(in) + 45.0f && meet <= cfg.swingSeconds) {
				whip = -1.0f;
				player.Mark();
				follower.Mark();
				Enter(Phase::kSwing);
			}
			return Event::kNone;
		}

		Event UpdateOffer(const Input& in)
		{
			Aim(in);
			TrackSpeed(in);
			clock += in.dt;

			const bool inRange = Distance(in) < cfg.offerRange;
			const bool leaving = (timer > cfg.offerSeconds || !inRange) && !steering;
			follower.Ready(clock);
			// Someone sprinting in leaves no time for a leisurely wave.
			const bool rushing = closing > 300.0f;
			follower.RaiseWeight(leaving ? -in.dt / 0.5f : in.dt / (rushing ? 0.2f : 0.4f));

			// Take over the walk once the player is close and clearly heading for the hand.
			const Vec3  toFeet = Flat(in.follower.feet - in.player.feet);
			const float ahead = Length(toFeet);
			const bool  heading = Dot(Normalize(Flat(in.wish), Vec3{}), Normalize(toFeet)) > 0.5f;
			const bool  level = std::fabs(in.player.feet.z - in.follower.feet.z) < 40.0f;
			const bool  offered = !leaving && follower.out.weight > (rushing ? 0.3f : 0.6f);
			const bool  canGuide = cfg.takeover && in.pathClear && heading && !leaving && ahead > 45.0f;
			// Running, and above all sprinting, needs room to slow down first.
			const float braking = std::max(0.0f, closing - 130.0f) * 0.3f + std::max(0.0f, closing - 380.0f) * 2.0f;
			if (canGuide && !steering && offered && ahead < TouchGap(in) * kComfort + cfg.leadFeet * kFoot + braking)
				StartSteering(in);

			// The player's own hand comes out early, about a second before the smack.
			const float meet = TimeToMeet(in);
			const bool  coming = offered && level && (steering || (heading && meet < 1.1f));
			player.Ready(clock + 2.0f);
			player.RaiseWeight(coming ? in.dt / 0.32f : -in.dt / 0.4f);
			MoveBodies(coming ? keys::kReady.body : BodyPose{}, leaving ? BodyPose{} : keys::kReady.body, 8.0f, in.dt);

			if (leaving && follower.out.weight <= 0.0f && timer > cfg.offerSeconds) {
				cooldown = cfg.cooldownSeconds * 0.5f;
				EndAll();
				return Event::kIgnored;
			}
			if (canGuide && !steering)
				return Event::kNone;  // let the walk line things up before swinging

			const bool facing = Dot(in.player.forward, toFollower) > 0.35f;
			if (offered && facing && level && meet <= cfg.swingSeconds) {
				whip = -1.0f;
				player.Mark();
				follower.Mark();
				Enter(Phase::kSwing);
			}
			return Event::kNone;
		}

		Event UpdateSwing(const Input& in)
		{
			Aim(in);
			TrackSpeed(in);
			contact = Contact(in);
			if (byPlayer && (CloseEnough(in)))
				arrived = true;
			player.RaiseWeight(in.dt / 0.18f);
			follower.RaiseWeight(in.dt / 0.18f);

			if (whip < 0.0f) {
				const float t = Clamp01(timer / PullSeconds());
				player.Pull(t, byPlayer);
				follower.Pull(t, byPlayer);
				const BodyPose drawn = byPlayer ? keys::kWind.body : keys::kPull.body;
				MoveBodies(drawn, drawn, 11.0f, in.dt);

				// Stay drawn back until the other hand is nearly in reach, whatever the walking speed.
				const float meet = TimeToMeet(in);
				const bool  ripe = t >= 1.0f && meet <= WhipSeconds();
				const bool  rushed = t >= 0.45f && meet <= WhipSeconds() * 0.7f;
				const bool  lingering = CanTouch(in) && (timer > PullSeconds() + 0.35f || (t >= 0.45f && closing < 0.0f));
				if (ripe || rushed || lingering) {
					whip = 0.0f;
					player.Mark();
					follower.Mark();
				} else if (timer > cfg.swingSeconds + (steering || byPlayer ? 4.0f : 1.4f)) {
					return Miss();
				}
				return Event::kNone;
			}

			whip += in.dt;
			const float t = Clamp01(whip / WhipSeconds());
			player.Whip(t, contact, toFollower, byPlayer);
			follower.Whip(t, contact, -toFollower, byPlayer);
			finish = passing > 300.0f ? Finish::kTorn : byPlayer && passing < 70.0f ? Finish::kBounce : Finish::kAcross;
			MoveBodies(SmackBody(), SmackBody(), 20.0f, in.dt);
			if (t >= 1.0f && CanTouch(in)) {
				touched = true;
				cooldown = cfg.cooldownSeconds;
				player.Touch(contact, toFollower);
				follower.Touch(contact, -toFollower);
				Enter(Phase::kContact);
				return Event::kContact;
			}
			if (whip > WhipSeconds() + (steering || byPlayer ? 0.5f : 0.15f))
				return Miss();
			return Event::kNone;
		}

		Event Miss()
		{
			Release();
			cooldown = cfg.cooldownSeconds * 0.25f;
			return Event::kMissed;
		}

		void Release()
		{
			player.Mark();
			follower.Mark();
			relaxing = !touched;
			Enter(Phase::kFollow);
		}

		void EndAll()
		{
			player.Reset();
			follower.Reset();
			Enter(Phase::kIdle);
		}

		void UpdateFollow(const Input& in)
		{
			const float     kSweep = finish == Finish::kTorn ? 0.20f : finish == Finish::kBounce ? 0.24f : 0.28f;
			constexpr float kPause = 0.04f;
			const float     total = touched ? std::max(cfg.followSeconds, kSweep + kPause + 0.2f) : 0.4f;
			const float     relaxFrom = touched ? kSweep + kPause : 0.0f;

			if (!relaxing && timer >= relaxFrom) {
				player.Mark();
				follower.Mark();
				relaxing = true;
			}
			if (!relaxing) {
				player.Sweep(timer / kSweep, finish);
				follower.Sweep(timer / (kSweep * (2.0f - vary)), finish);
				const BodyPose end = Performer::End(finish).body;
				MoveBodies(end, end, 13.0f, in.dt);
			} else {
				const float t = Clamp01((timer - relaxFrom) / (total - relaxFrom));
				player.Relax(t);
				follower.Relax(t);
				// A small nod of thanks from the follower on the way out.
				const BodyPose nod{ 0, 2, 0, touched && t < 0.45f ? 10.0f : 0.0f };
				MoveBodies(BodyPose{}, t < 0.45f && touched ? nod : BodyPose{}, touched ? 9.0f : 14.0f, in.dt);
			}
			// Hold on until the body has settled, and until the walk is over.
			const bool settled = player.out.body.Size() < 0.3f && follower.out.body.Size() < 0.3f;
			if (timer >= total && (settled || timer > total + 1.0f) && !steering)
				EndAll();
		}
	};
}
