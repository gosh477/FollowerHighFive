#pragma once
// Small standalone maths library plus the arm IK solver.
// Nothing in here touches the game, so it can be unit tested on any machine.
#include <algorithm>
#include <cmath>

namespace hf
{
	struct Vec3
	{
		float x{}, y{}, z{};
		Vec3  operator+(const Vec3& b) const { return { x + b.x, y + b.y, z + b.z }; }
		Vec3  operator-(const Vec3& b) const { return { x - b.x, y - b.y, z - b.z }; }
		Vec3  operator-() const { return { -x, -y, -z }; }
		Vec3  operator*(float s) const { return { x * s, y * s, z * s }; }
	};

	inline float Dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
	inline Vec3  Cross(const Vec3& a, const Vec3& b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
	inline float Length(const Vec3& a) { return std::sqrt(Dot(a, a)); }
	inline Vec3  Normalize(const Vec3& a, const Vec3& fallback = { 0, 0, 1 })
	{
		const float l = Length(a);
		return l > 1e-5f ? a * (1.0f / l) : fallback;
	}
	inline Vec3  Lerp(const Vec3& a, const Vec3& b, float t) { return a + (b - a) * t; }
	inline float Clamp01(float t) { return std::clamp(t, 0.0f, 1.0f); }
	inline float Smooth(float t)
	{
		t = Clamp01(t);
		return t * t * (3.0f - 2.0f * t);
	}
	// Any unit vector at right angles to a.
	inline Vec3 AnyPerp(const Vec3& a) { return Normalize(Cross(a, std::fabs(a.z) < 0.9f ? Vec3{ 0, 0, 1 } : Vec3{ 1, 0, 0 })); }

	// Column-vector convention, same as RE::NiMatrix3: world = parent * local.
	struct Mat3
	{
		float m[3][3]{ { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };

		static Mat3 FromColumns(const Vec3& a, const Vec3& b, const Vec3& c)
		{
			Mat3 r;
			r.m[0][0] = a.x; r.m[1][0] = a.y; r.m[2][0] = a.z;
			r.m[0][1] = b.x; r.m[1][1] = b.y; r.m[2][1] = b.z;
			r.m[0][2] = c.x; r.m[1][2] = c.y; r.m[2][2] = c.z;
			return r;
		}
		Mat3 operator*(const Mat3& b) const
		{
			Mat3 r;
			for (int i = 0; i < 3; ++i)
				for (int j = 0; j < 3; ++j)
					r.m[i][j] = m[i][0] * b.m[0][j] + m[i][1] * b.m[1][j] + m[i][2] * b.m[2][j];
			return r;
		}
		Vec3 operator*(const Vec3& v) const
		{
			return { m[0][0] * v.x + m[0][1] * v.y + m[0][2] * v.z,
				m[1][0] * v.x + m[1][1] * v.y + m[1][2] * v.z,
				m[2][0] * v.x + m[2][1] * v.y + m[2][2] * v.z };
		}
		Mat3 Transpose() const
		{
			Mat3 r;
			for (int i = 0; i < 3; ++i)
				for (int j = 0; j < 3; ++j)
					r.m[i][j] = m[j][i];
			return r;
		}
	};

	struct Quat
	{
		float w{ 1 }, x{}, y{}, z{};
	};

	inline Quat Normalize(const Quat& q)
	{
		const float l = std::sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
		return l > 1e-8f ? Quat{ q.w / l, q.x / l, q.y / l, q.z / l } : Quat{};
	}

	inline Quat ToQuat(const Mat3& a)
	{
		const auto& m = a.m;
		const float t = m[0][0] + m[1][1] + m[2][2];
		Quat        q;
		if (t > 0.0f) {
			const float s = std::sqrt(t + 1.0f) * 2.0f;
			q = { 0.25f * s, (m[2][1] - m[1][2]) / s, (m[0][2] - m[2][0]) / s, (m[1][0] - m[0][1]) / s };
		} else if (m[0][0] > m[1][1] && m[0][0] > m[2][2]) {
			const float s = std::sqrt(1.0f + m[0][0] - m[1][1] - m[2][2]) * 2.0f;
			q = { (m[2][1] - m[1][2]) / s, 0.25f * s, (m[0][1] + m[1][0]) / s, (m[0][2] + m[2][0]) / s };
		} else if (m[1][1] > m[2][2]) {
			const float s = std::sqrt(1.0f + m[1][1] - m[0][0] - m[2][2]) * 2.0f;
			q = { (m[0][2] - m[2][0]) / s, (m[0][1] + m[1][0]) / s, 0.25f * s, (m[1][2] + m[2][1]) / s };
		} else {
			const float s = std::sqrt(1.0f + m[2][2] - m[0][0] - m[1][1]) * 2.0f;
			q = { (m[1][0] - m[0][1]) / s, (m[0][2] + m[2][0]) / s, (m[1][2] + m[2][1]) / s, 0.25f * s };
		}
		return Normalize(q);
	}

	inline Mat3 ToMat(const Quat& q)
	{
		Mat3 r;
		r.m[0][0] = 1 - 2 * (q.y * q.y + q.z * q.z);
		r.m[0][1] = 2 * (q.x * q.y - q.w * q.z);
		r.m[0][2] = 2 * (q.x * q.z + q.w * q.y);
		r.m[1][0] = 2 * (q.x * q.y + q.w * q.z);
		r.m[1][1] = 1 - 2 * (q.x * q.x + q.z * q.z);
		r.m[1][2] = 2 * (q.y * q.z - q.w * q.x);
		r.m[2][0] = 2 * (q.x * q.z - q.w * q.y);
		r.m[2][1] = 2 * (q.y * q.z + q.w * q.x);
		r.m[2][2] = 1 - 2 * (q.x * q.x + q.y * q.y);
		return r;
	}

	inline Mat3 AxisAngle(const Vec3& axis, float angle)
	{
		const float s = std::sin(angle * 0.5f);
		return ToMat({ std::cos(angle * 0.5f), axis.x * s, axis.y * s, axis.z * s });
	}

	// Shortest rotation that turns direction a into direction b (both unit length).
	inline Mat3 RotationBetween(const Vec3& a, const Vec3& b)
	{
		const float d = Dot(a, b);
		if (d < -0.9999f)
			return AxisAngle(AnyPerp(a), 3.14159265f);
		const Vec3 c = Cross(a, b);
		return ToMat(Normalize(Quat{ 1.0f + d, c.x, c.y, c.z }));
	}

	inline Mat3 Slerp(const Mat3& a, const Mat3& b, float t)
	{
		if (t <= 0.0f)
			return a;
		if (t >= 1.0f)
			return b;
		const Quat qa = ToQuat(a);
		Quat       qb = ToQuat(b);
		float      d = qa.w * qb.w + qa.x * qb.x + qa.y * qb.y + qa.z * qb.z;
		if (d < 0.0f) {
			d = -d;
			qb = { -qb.w, -qb.x, -qb.y, -qb.z };
		}
		float ka = 1.0f - t, kb = t;
		if (d < 0.9995f) {
			const float th = std::acos(std::min(d, 1.0f));
			ka = std::sin((1.0f - t) * th) / std::sin(th);
			kb = std::sin(t * th) / std::sin(th);
		}
		return ToMat(Normalize(Quat{ qa.w * ka + qb.w * kb, qa.x * ka + qb.x * kb, qa.y * ka + qb.y * kb, qa.z * ka + qb.z * kb }));
	}

	struct Xform
	{
		Mat3  rot;
		Vec3  pos;
		float scale{ 1.0f };

		Xform operator*(const Xform& c) const { return { rot * c.rot, pos + rot * (c.pos * scale), scale * c.scale }; }
		Vec3  operator*(const Vec3& p) const { return pos + rot * (p * scale); }
	};

	// The local transform that puts a child exactly at world, wherever its parent has gone.
	inline Xform LocalFor(const Xform& parent, const Xform& world)
	{
		const Mat3 back = parent.rot.Transpose();
		return { back * world.rot, back * (world.pos - parent.pos) * (1.0f / parent.scale), world.scale / parent.scale };
	}

	// ---------------------------------------------------------------- arm IK

	struct Arm
	{
		Xform parent;               // world transform of the clavicle (upper arm's parent)
		Xform upper, fore, hand;    // local transforms, as animated this frame
		Vec3  index, middle, pinky; // finger base positions, local to the hand
		bool  rightHand{ true };
	};

	struct PalmGoal
	{
		Vec3 point;   // world position the surface of the palm should touch
		Vec3 normal;  // world direction the palm faces
		Vec3 up;      // rough direction the fingers point
		Vec3 pole;    // rough direction the elbow points
	};

	struct ArmPose
	{
		Mat3 upper, fore, hand;  // new local rotations
		bool reached{ false };   // false when the goal was too far and the arm was only stretched toward it
	};

	struct Palm
	{
		Mat3 basis;   // columns: across, fingers, normal - in hand space
		Vec3 centre;  // palm surface point - in hand space
	};

	// Works out where the palm is from the finger bones, so no bone axis convention is assumed.
	inline Palm MeasurePalm(const Arm& arm)
	{
		const Vec3 fingers = Normalize(arm.middle);
		Vec3       across = arm.index - arm.pinky;
		across = Normalize(across - fingers * Dot(across, fingers), AnyPerp(fingers));
		const Vec3 normal = arm.rightHand ? Cross(across, fingers) : Cross(fingers, across);
		return { Mat3::FromColumns(across, fingers, normal), arm.middle * 0.8f + normal * 2.0f };
	}

	inline float ArmReach(const Arm& arm)
	{
		const Xform u = arm.parent * arm.upper;
		const Xform f = u * arm.fore;
		const Xform h = f * arm.hand;
		return Length(f.pos - u.pos) + Length(h.pos - f.pos);
	}

	// ---------------------------------------------------------------- open hand

	struct Finger
	{
		Xform base, mid, tip;  // local transforms; base is relative to the hand
	};

	// Straightens a finger so the palm is flat. side fans the fingers apart a little.
	inline Finger OpenFinger(Finger f, const Palm& palm, float side, float weight)
	{
		const Vec3 across{ palm.basis.m[0][0], palm.basis.m[1][0], palm.basis.m[2][0] };
		const Vec3 along{ palm.basis.m[0][1], palm.basis.m[1][1], palm.basis.m[2][1] };
		auto       aim = [weight](Mat3& rot, const Vec3& bone, const Vec3& to) {
			rot = Slerp(rot, RotationBetween(Normalize(rot * bone), Normalize(to)) * rot, weight);
		};
		aim(f.base.rot, f.mid.pos, along + across * side);
		aim(f.mid.rot, f.tip.pos, f.mid.pos);
		aim(f.tip.rot, f.tip.pos, f.tip.pos);
		return f;
	}

	// World-space hand rotation and wrist position for a goal.
	inline void SolveWrist(const Arm& arm, const PalmGoal& goal, Mat3& handRot, Vec3& wrist)
	{
		const Palm  palm = MeasurePalm(arm);
		const float handScale = arm.parent.scale * arm.upper.scale * arm.fore.scale * arm.hand.scale;
		const Vec3  n = Normalize(goal.normal);
		const Vec3  f = Normalize(goal.up - n * Dot(goal.up, n), AnyPerp(n));
		const Vec3  a = arm.rightHand ? Cross(f, n) : Cross(n, f);
		handRot = Mat3::FromColumns(a, f, n) * palm.basis.Transpose();
		wrist = goal.point - handRot * (palm.centre * handScale);
	}

	inline ArmPose SolveArm(const Arm& arm, const PalmGoal& goal, float weight)
	{
		ArmPose out{ arm.upper.rot, arm.fore.rot, arm.hand.rot, false };
		if (weight <= 0.0f)
			return out;

		Mat3 handRot;
		Vec3 wrist;
		SolveWrist(arm, goal, handRot, wrist);

		Xform       upper = arm.parent * arm.upper;
		Xform       fore = upper * arm.fore;
		const Vec3  s = upper.pos;
		const float a = Length(fore.pos - s);
		const float b = Length((fore * arm.hand).pos - fore.pos);
		if (a < 1e-3f || b < 1e-3f)
			return out;

		// Triangle: shoulder, elbow, wrist.
		const Vec3  toWrist = wrist - s;
		const float want = Length(toWrist);
		const float reach = std::clamp(want, std::fabs(a - b) + 0.1f, (a + b) * 0.995f);
		out.reached = std::fabs(want - reach) < 0.05f;
		const Vec3  dir = Normalize(toWrist);
		const Vec3  pole = Normalize(goal.pole - dir * Dot(goal.pole, dir), AnyPerp(dir));
		const float along = (a * a + reach * reach - b * b) / (2.0f * reach);
		const float side = std::sqrt(std::max(0.0f, a * a - along * along));
		const Vec3  elbow = s + dir * along + pole * side;
		const Vec3  end = s + dir * reach;

		// Upper arm: swing it so the elbow lands on the solved spot.
		upper.rot = RotationBetween(Normalize(fore.pos - s), Normalize(elbow - s)) * upper.rot;
		const Mat3 upperLocal = arm.parent.rot.Transpose() * upper.rot;

		// Forearm: swing it so the wrist lands on target.
		fore = upper * arm.fore;
		const Vec3 axis = Normalize(end - fore.pos);
		fore.rot = RotationBetween(Normalize((fore * arm.hand).pos - fore.pos), axis) * fore.rot;

		// Roll the forearm to share the hand's twist, otherwise the wrist skin pinches.
		const Quat twist = ToQuat(handRot * (fore.rot * arm.hand.rot).Transpose());
		float      roll = 2.0f * std::atan2(twist.x * axis.x + twist.y * axis.y + twist.z * axis.z, twist.w);
		if (roll > 3.14159265f)
			roll -= 6.2831853f;
		if (roll < -3.14159265f)
			roll += 6.2831853f;
		fore.rot = AxisAngle(axis, roll * 0.6f) * fore.rot;
		const Mat3 foreLocal = upper.rot.Transpose() * fore.rot;
		const Mat3 handLocal = fore.rot.Transpose() * handRot;

		out.upper = Slerp(arm.upper.rot, upperLocal, weight);
		out.fore = Slerp(arm.fore.rot, foreLocal, weight);
		out.hand = Slerp(arm.hand.rot, handLocal, weight);
		return out;
	}
}
