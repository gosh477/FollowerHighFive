#pragma once
// The choreography: where the hand goes and how the upper body moves with it.
//
// Everything is for the left hand. Poses are written from the performer's own point of view
// (forward, left, up), so the player and the follower share them.
#include "HighFiveMath.h"

namespace hf
{
	struct BodyPose
	{
		// Degrees.
		float twist{ 0 };  // + turns the left shoulder back, - swings it forward
		float lean{ 0 };   // + leans forward
		float shrug{ 0 };  // + raises the left shoulder
		float nod{ 0 };    // + dips the head

		BodyPose operator*(float s) const { return { twist * s, lean * s, shrug * s, nod * s }; }
		float    Size() const { return std::fabs(twist) + std::fabs(lean) + std::fabs(shrug) + std::fabs(nod); }
	};

	struct HandPose
	{
		float    weight{ 0 };  // 0 = pure animation, 1 = pure IK
		PalmGoal goal;
		BodyPose body;
		bool     Visible() const { return weight > 0.0f || body.Size() > 0.01f; }
	};

	struct Facing
	{
		Vec3 forward{ 0, 1, 0 };
		Vec3 Left() const { return Cross({ 0, 0, 1 }, forward); }
		Vec3 World(const Vec3& own) const { return forward * own.x + Left() * own.y + Vec3{ 0, 0, own.z }; }
	};

	// A pose in the performer's own space. Distances are for an arm 46 units long and scale with the real one.
	struct Key
	{
		Vec3     hand;     // palm, from the shoulder
		Vec3     palm;     // direction the palm faces
		Vec3     fingers;  // direction the fingers point
		Vec3     elbow;
		BodyPose body;
	};

	namespace keys
	{
		//                         forward left  up        palm                 fingers                elbow              twist lean shrug nod
		inline constexpr Key kReady{ { 14, 32, -17 }, { 1, -0.35f, 0.05f }, { 0.35f, 1, 0.1f }, { -0.2f, -0.3f, -1 }, { 6, 1, 2, 0 } };
		inline constexpr Key kPull{ { -10, 35, -14 }, { 1, 0.1f, 0 }, { -0.1f, 1, 0.05f }, { -0.7f, 0.1f, -1 }, { 24, -3, 8, 0 } };
		inline constexpr Key kSweep{ { 29, 0, -2 }, { 0.35f, -1, 0 }, { 0.6f, -0.3f, 1 }, { -0.1f, 0.6f, -1 }, { -15, 6, 1, 0 } };
		inline constexpr Key kRest{ { 31, -12, -6 }, { -0.75f, -0.65f, 0 }, { 0.3f, -0.6f, 0.75f }, { 0, 0.7f, -1 }, { -15, 5, 0, 0 } };
		// Your own raised hand, calling someone over.
		inline constexpr Key kCall{ { 24, 13, 9 }, { 1, 0.1f, 0 }, { 0, 0.15f, 1 }, { 0, 0.7f, -1 }, { 4, 0, 5, 0 } };
		inline constexpr Key kWind{ { 10, 20, 9 }, { 1, 0.1f, 0.15f }, { -0.15f, 0.3f, 1 }, { -0.2f, 0.5f, -1 }, { 16, -2, 7, 0 } };  // drawn back from there
		// After a slap at a sprint the hands are torn apart: out to the side, then trailing behind.
		inline constexpr Key kTorn{ { 7, 38, -3 }, { 1, -0.1f, 0 }, { 0.1f, 0.9f, 0.25f }, { -0.4f, 0, -1 }, { 14, 2, 4, 0 } };
		inline constexpr Key kTrail{ { -17, 30, -18 }, { 1, 0.2f, -0.2f }, { -0.3f, 1, -0.25f }, { -0.8f, 0.1f, -1 }, { 26, 2, 3, 0 } };
		// After a standing one they bounce off and drop on their own side.
		inline constexpr Key kBounce{ { 20, 13, 2 }, { 1, 0.1f, 0 }, { 0.15f, 0.15f, 1 }, { 0.2f, 0.45f, -1 }, { 2, 0, 3, 0 } };
		inline constexpr Key kDrop{ { 21, 13, -11 }, { 0.8f, -0.4f, -0.2f }, { 0.6f, 0.3f, 0.8f }, { 0, 0.2f, -1 }, { 0, 1, 1, 0 } };
		inline constexpr BodyPose kSmack{ -10, 7, 4, 0 };
		inline constexpr BodyPose kFastSmack{ 2, 5, 5, 0 };
	}

	inline PalmGoal FromKey(const Key& k, const Facing& face, const Vec3& shoulder, float reach)
	{
		return { shoulder + face.World(k.hand) * (reach / 46.0f), Normalize(face.World(k.palm)), Normalize(face.World(k.fingers)), face.World(k.elbow) };
	}

	// Turns the hand smoothly from one direction to another, the way a wrist would.
	inline void BlendHand(PalmGoal& out, const PalmGoal& a, const PalmGoal& b, float t)
	{
		auto frame = [](const PalmGoal& g) {
			const Vec3 n = Normalize(g.normal);
			const Vec3 f = Normalize(g.up - n * Dot(g.up, n), AnyPerp(n));
			return Mat3::FromColumns(Cross(f, n), f, n);
		};
		const Mat3 m = Slerp(frame(a), frame(b), t);
		out.up = { m.m[0][1], m.m[1][1], m.m[2][1] };
		out.normal = { m.m[0][2], m.m[1][2], m.m[2][2] };
		out.pole = Lerp(a.pole, b.pole, t);
	}

	inline PalmGoal Blend(const PalmGoal& a, const PalmGoal& b, float t)
	{
		PalmGoal g;
		BlendHand(g, a, b, t);
		g.point = Lerp(a.point, b.point, t);
		return g;
	}

	inline Vec3 Curve(const Vec3& a, const Vec3& control, const Vec3& b, float t)
	{
		return Lerp(Lerp(a, control, t), Lerp(control, b, t), t);
	}

	// How the hands part after the smack.
	enum class Finish
	{
		kAcross,  // walking or jogging: sweeps on across the body
		kTorn,    // sprinting: the speed pulls the hands apart and back
		kBounce,  // standing face to face: springs back and drops
	};

	// One person's side of the high five.
	class Performer
	{
	public:
		HandPose out;

		void Reset()
		{
			out = {};
			speed = {};
			faceReady = false;
		}

		// Called once per frame before anything else.
		void Begin(const Vec3& shoulderNow, const Vec3& forward, float reachNow, float dt)
		{
			shoulder = shoulderNow;
			reach = reachNow;
			if (!faceReady) {
				face.forward = Normalize(forward, { 0, 1, 0 });
				faceReady = true;
			}
			face.forward = Normalize(Lerp(face.forward, forward, std::min(1.0f, dt * 12.0f)), face.forward);
		}

		// Remembers the current pose relative to the shoulder, as the start of the next move.
		void Mark()
		{
			from = out.goal;
			from.point = from.point - shoulder;
			fromWeight = out.weight;
		}

		void Ready(float clock)
		{
			out.goal = FromKey(keys::kReady, face, shoulder, reach);
			// Nobody holds a hand out perfectly still.
			out.goal.point = out.goal.point + face.World({ std::sin(clock * 1.3f + 1.0f) * 0.7f, std::sin(clock * 0.9f) * 0.6f, std::sin(clock * 2.1f) * 0.8f });
		}

		void Pull(float t, bool raised)
		{
			out.goal = Blend(Start(), FromKey(raised ? keys::kWind : keys::kPull, face, shoulder, reach), Smooth(t));
		}

		// Low and out, then up and in, fastest at the end. A raised hand comes straight forward instead.
		void Whip(float t, const Vec3& contact, const Vec3& toOther, bool raised)
		{
			const PalmGoal a = Start();
			const PalmGoal b = Touching(contact, toOther);
			const float    s = std::pow(Clamp01(t), 1.5f);
			BlendHand(out.goal, a, b, s);
			const Vec3 control = Lerp(a.point, b.point, 0.5f) + face.World(raised ? Vec3{ 1, 3, 3 } : Vec3{ -2, 5, -8 }) * (reach / 46.0f);
			out.goal.point = Curve(a.point, control, b.point, s);
		}

		void Touch(const Vec3& contact, const Vec3& toOther)
		{
			out.goal = Touching(contact, toOther);
			out.weight = 1.0f;
		}

		// A hand raised high to call someone over.
		void Call(float clock)
		{
			out.goal = FromKey(keys::kCall, face, shoulder, reach);
			out.goal.point = out.goal.point + face.World({ std::sin(clock * 1.1f) * 0.6f, std::sin(clock * 1.7f) * 0.9f, std::sin(clock * 1.4f) * 0.6f });
		}

		static const Key& Middle(Finish f) { return f == Finish::kTorn ? keys::kTorn : f == Finish::kBounce ? keys::kBounce : keys::kSweep; }
		static const Key& End(Finish f) { return f == Finish::kTorn ? keys::kTrail : f == Finish::kBounce ? keys::kDrop : keys::kRest; }

		// Follow-through, slowing down as it arrives.
		void Sweep(float t, Finish f)
		{
			const PalmGoal a = Start();
			const PalmGoal mid = FromKey(Middle(f), face, shoulder, reach);
			const PalmGoal b = FromKey(End(f), face, shoulder, reach);
			const float    left = 1.0f - Clamp01(t);
			const float    s = 1.0f - left * left;
			if (s < 0.5f)
				BlendHand(out.goal, a, mid, s * 2.0f);
			else
				BlendHand(out.goal, mid, b, s * 2.0f - 1.0f);
			out.goal.point = Curve(a.point, mid.point * 2.0f - (a.point + b.point) * 0.5f, b.point, s);
		}

		// Lets the arm fall back to whatever the game is animating.
		void Relax(float t)
		{
			out.goal = Start();
			out.goal.point = out.goal.point + face.World({ -3, 8, -18 }) * (Smooth(t) * reach / 46.0f);
			out.weight = fromWeight * (1.0f - Smooth(t));
		}

		void RaiseWeight(float amount) { out.weight = std::clamp(out.weight + amount, 0.0f, 1.0f); }

		// Springs the upper body toward a pose. Higher stiffness = snappier.
		void MoveBody(const BodyPose& want, float stiffness, float dt)
		{
			auto spring = [&](float& x, float& v, float target) {
				// Exact critically damped step, stable at any frame rate.
				const float decay = std::exp(-stiffness * dt);
				const float d = x - target;
				const float k = (v + d * stiffness) * dt;
				v = (v - k * stiffness) * decay;
				x = target + (d + k) * decay;
			};
			spring(out.body.twist, speed.twist, want.twist);
			spring(out.body.lean, speed.lean, want.lean);
			spring(out.body.shrug, speed.shrug, want.shrug);
			spring(out.body.nod, speed.nod, want.nod);
		}

	private:
		Facing   face;
		Vec3     shoulder;
		float    reach{ 46 };
		bool     faceReady{ false };
		PalmGoal from;
		float    fromWeight{ 0 };
		BodyPose speed;

		PalmGoal Start() const
		{
			PalmGoal g = from;
			g.point = g.point + shoulder;
			return g;
		}

		PalmGoal Touching(const Vec3& contact, const Vec3& toOther) const
		{
			// Fingers up, tipped slightly outward.
			return { contact, toOther, Normalize(Vec3{ 0, 0, 1 } + face.Left() * 0.25f), face.World({ -0.2f, 0.6f, -1 }) };
		}
	};
}
