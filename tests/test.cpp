// Runs without the game: g++ -std=c++20 -I../src test.cpp && ./a.out
#include "../src/HighFiveConfig.h"
#include "../src/InputRoute.h"
#include <cstdio>
#include <fstream>
#include <random>
#include <sstream>
using namespace hf;

int  fails = 0, checks = 0;
void Check(bool ok, const char* what)
{
	++checks;
	if (!ok && ++fails < 20)
		std::printf("FAIL %s\n", what);
}
std::mt19937 rng(7);
float        R(float a, float b) { return std::uniform_real_distribution<float>(a, b)(rng); }
Mat3         RandRot() { return ToMat(Normalize(Quat{ R(-1, 1), R(-1, 1), R(-1, 1), R(-1, 1) })); }
bool         Ortho(const Mat3& m)
{
	const Mat3 i = m * m.Transpose();
	for (int r = 0; r < 3; ++r)
		for (int c = 0; c < 3; ++c)
			if (std::fabs(i.m[r][c] - (r == c)) > 1e-3f)
				return false;
	return Dot(Cross({ m.m[0][0], m.m[1][0], m.m[2][0] }, { m.m[0][1], m.m[1][1], m.m[2][1] }), { m.m[0][2], m.m[1][2], m.m[2][2] }) > 0.99f;
}

// Arm with roughly human proportions (Skyrim units) and arbitrary bone axes.
Arm MakeArm(const Vec3& shoulder, float yaw, float scale, bool random)
{
	Arm a;
	a.parent = { AxisAngle({ 0, 0, 1 }, yaw), shoulder, scale };
	a.upper = { AxisAngle({ 0, 1, 0 }, 3.0f), {}, 1 };
	a.fore = { AxisAngle({ 1, 0, 0 }, -0.3f), { 0, 0, 26 }, 1 };
	a.hand = { AxisAngle({ 0, 0, 1 }, 1.4f), { 0, 0, 20 }, 1 };
	if (random) {
		a.parent.rot = RandRot();
		a.upper.rot = RandRot();
		a.fore.rot = RandRot();
		a.hand.rot = RandRot();
	}
	a.index = { -2.5f, 0.3f, 8 };
	a.middle = { 0, 0, 8.5f };
	a.pinky = { 3.5f, -0.2f, 7 };
	return a;
}
struct Posed { Vec3 palm, normal, fingers, elbow, shoulder; };
Posed Apply(Arm a, const ArmPose& p)
{
	const Palm palm = MeasurePalm(a);
	a.upper.rot = p.upper; a.fore.rot = p.fore; a.hand.rot = p.hand;
	const Xform u = a.parent * a.upper, f = u * a.fore, h = f * a.hand;
	return { h * palm.centre, h.rot * (palm.basis * Vec3{ 0, 0, 1 }), h.rot * (palm.basis * Vec3{ 0, 1, 0 }), f.pos, u.pos };
}

// A left arm on a body at the given spot, with the upper body twisted the way plugin.cpp does it.
Arm LeftArm(Vec3 at, Vec3 f, float s, const BodyPose& body = {})
{
	const Mat3 turn = AxisAngle({ 0, 0, 1 }, body.twist * 0.01745329f);
	const Vec3 out = turn * (Cross({ 0, 0, 1 }, f) * (17 * s));
	Arm        a = MakeArm(at + out + Vec3{ 0, 0, 105 * s }, 0, s, false);
	a.parent.rot = turn * AxisAngle({ 0, 0, 1 }, -std::atan2(f.x, f.y));
	a.rightHand = false;
	std::swap(a.index.x, a.pinky.x);
	a.index.x = 2.5f;
	a.pinky.x = -3.5f;
	return a;
}
Body Measure(const Arm& a, Vec3 feet, Vec3 f) { return { (a.parent * a.upper).pos, feet, f, ArmReach(a), Length(MeasurePalm(a).centre) * a.parent.scale }; }

void TestIK()
{
	for (int i = 0; i < 20000; ++i) {
		Arm        a = MakeArm({ R(-9000, 9000), R(-9000, 9000), R(-3000, 3000) }, 0, R(0.85f, 1.15f), true);
		a.rightHand = i & 1;
		const Vec3 s = (a.parent * a.upper).pos;
		PalmGoal   g{ s + Normalize(Vec3{ R(-1, 1), R(-1, 1), R(-1, 1) }) * R(16, 30), Normalize(Vec3{ R(-1, 1), R(-1, 1), 0 }), { 0, 0, 1 }, { 0, 0, -1 } };
		const auto p = SolveArm(a, g, 1.0f);
		Check(Ortho(p.upper) && Ortho(p.fore) && Ortho(p.hand), "rotations stay valid");
		const auto r = Apply(a, p);
		if (p.reached) {
			Check(Length(r.palm - g.point) < 0.15f, "palm lands on the goal");
			Check(Dot(r.normal, g.normal) > 0.999f, "palm faces the goal");
			Check(r.fingers.z > 0.99f, "fingers point up");
		}
		const auto zero = Apply(a, SolveArm(a, g, 0.0f)), none = Apply(a, { a.upper.rot, a.fore.rot, a.hand.rot, false });
		Check(Length(zero.palm - none.palm) < 1e-3f, "weight 0 leaves the animation alone");
		const auto half = SolveArm(a, g, 0.5f);
		Check(Ortho(half.upper) && Ortho(half.fore) && Ortho(half.hand), "half blend is valid");
	}
	// Skeletons with extra bones between the joints, handled the way plugin.cpp does it.
	for (int i = 0; i < 5000; ++i) {
		Arm         a = MakeArm({ R(-900, 900), R(-900, 900), 100 }, 0, 1, true);
		const Xform foreNode = a.fore, handNode = a.hand;
		const Xform extraA{ RandRot(), { R(-2, 2), R(-2, 2), R(-2, 2) }, 1 }, extraB{ RandRot(), { R(-2, 2), R(-2, 2), R(-2, 2) }, 1 };
		a.fore = extraA * foreNode;
		a.hand = extraB * handNode;
		const Vec3     s = (a.parent * a.upper).pos;
		const PalmGoal g{ s + Normalize(Vec3{ R(-1, 1), R(-1, 1), R(-1, 1) }) * R(18, 28), { 0, 1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
		const auto     p = SolveArm(a, g, 1.0f);
		const Xform    u = a.parent * Xform{ p.upper, a.upper.pos, 1 };
		const Xform    f = u * extraA * Xform{ extraA.rot.Transpose() * p.fore, foreNode.pos, 1 };
		const Xform    h = f * extraB * Xform{ extraB.rot.Transpose() * p.hand, handNode.pos, 1 };
		if (p.reached)
			Check(Length(h * MeasurePalm(a).centre - g.point) < 0.2f, "extra bones in the arm still land the palm");
	}
	// Left hand held out to the left with the palm forward: the thumb must be on top.
	const Arm  left = LeftArm({}, { 0, 1, 0 }, 1);
	const Palm lp = MeasurePalm(left);
	Mat3 lr; Vec3 lw;
	SolveWrist(left, { { -40, 10, 90 }, { 0, 1, 0 }, { -1, 0, 0 }, { 0, 0, -1 } }, lr, lw);
	Check((lr * (lp.basis * Vec3{ 1, 0, 0 })).z > 0.99f, "left thumb points up when the hand is out to the side");
	// Anatomy: right hand raised, fingers up, facing +Y: thumb side must be toward the body (-X).
	Arm a = MakeArm({ 0, 0, 100 }, 0, 1, false);
	const Palm palm = MeasurePalm(a);
	Mat3 rot; Vec3 w;
	SolveWrist(a, { { 0, 30, 114 }, { 0, 1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } }, rot, w);
	Check((rot * (palm.basis * Vec3{ 1, 0, 0 })).x < -0.99f, "right thumb points inward");
}

struct Run { bool offered{}, contact{}, missed{}, ignored{}; float gap{ 999 }, facing{ 0 }, maxStep{ 0 }, endWeight{ 1 }; };

// Player runs in a straight line past a follower, the way the plugin drives it in game.
Run Simulate(float speed, float side, float fps, float followerScale, float stopAt, float dz = 0)
{
	HighFive h;
	h.cfg.minFightSeconds = 5;
	Run        r;
	const float dt = 1 / fps;
	float      y = -420;
	Vec3       last{};
	bool       have = false;
	for (float t = 0; t < 30; t += dt) {
		const bool fight = t < 8;
		if (r.offered && h.follower.out.weight > 0.6f && y < stopAt)
			y += speed * dt;
		if (h.GetPhase() >= Phase::kSwing && y < stopAt)
			y += (r.offered && h.follower.out.weight > 0.6f) ? 0 : speed * dt;
		const float bob = std::sin(t * 12) * 1.5f;
		const Vec3 pf{ 0, 1, 0 }, ff{ 0, -1, 0 }, pat{ 0, y, dz + bob }, fat{ -side, 0, 0 };
		Input in;
		in.dt = dt; in.playerInCombat = fight; in.playerFree = in.followerFree = !fight;
		in.wish = pf;
		in.player = Measure(LeftArm(pat, pf, 1), { 0, y, dz }, pf);
		in.follower = Measure(LeftArm(fat, ff, followerScale), fat, ff);
		const Event e = h.Update(in);
		const Arm   pa = LeftArm(pat, pf, 1, h.player.out.body), fa = LeftArm(fat, ff, followerScale, h.follower.out.body);
		const auto  P = Apply(pa, SolveArm(pa, h.player.out.goal, h.player.out.weight));
		const auto  F = Apply(fa, SolveArm(fa, h.follower.out.goal, h.follower.out.weight));
		r.offered |= e == Event::kOffered;
		r.missed |= e == Event::kMissed;
		r.ignored |= e == Event::kIgnored;
		if (e == Event::kContact) {
			r.contact = true;
			r.gap = Length(P.palm - F.palm);
			r.facing = Dot(P.normal, F.normal);
		}
		const Vec3 rel = P.palm - pa.parent.pos;
		if (have)
			r.maxStep = std::max(r.maxStep, Length(rel - last) * fps);
		last = rel; have = true;
		if (r.contact || r.missed)
			r.endWeight = h.player.out.weight + h.follower.out.weight;
	}
	return r;
}

void TestSequence()
{
	std::puts("speed side  fps scale | contact gap  palms  peak hand speed");
	for (float speed : { 80.f, 200.f, 370.f, 500.f })
		for (float side : { 20.f, 45.f, 65.f })
			for (float fps : { 30.f, 60.f, 144.f })
				for (float sc : { 0.92f, 1.0f, 1.08f }) {
					const Run r = Simulate(speed, side, fps, sc, 1e9f);
					if (fps == 60 && sc == 1.0f)
						std::printf("%5.0f %4.0f %4.0f  %.2f |   %s   %.2f  %.2f  %.0f\n", speed, side, fps, sc, r.contact ? "yes" : "NO ", r.gap, r.facing, r.maxStep);
					Check(r.offered && r.contact, "runs past and connects");
					Check(r.gap < 0.5f, "palms meet");
					Check(r.facing < -0.99f, "palms face each other");
					Check(r.endWeight == 0, "arms fully released afterwards");
				}
	Check(Simulate(200, 30, 60, 1, -60).contact, "walking up and stopping connects");
	const Run far = Simulate(370, 260, 60, 1, 1e9f);
	Check(!far.contact, "running past far away never fakes a contact");
	const Run away = Simulate(0, 30, 60, 1, 1e9f);
	Check(!away.contact && away.ignored, "standing off leaves them hanging");

	HighFive h;
	Input    in;
	in.dt = 0.1f;
	in.playerInCombat = true;
	for (int i = 0; i < 30; ++i) h.Update(in);
	in.playerInCombat = false; in.playerFree = in.followerFree = true;
	bool offered = false;
	for (int i = 0; i < 100; ++i) offered |= h.Update(in) == Event::kOffered;
	Check(!offered, "short fights are skipped");
	in.force = true;
	h.Update(in);
	in.force = false;
	Check(h.Update(in) == Event::kOffered, "test key works");
	in.playerInCombat = true;
	for (int i = 0; i < 10; ++i) h.Update(in);
	Check(!h.Active(), "new combat cancels it");
}

// The same turns plugin.cpp makes in MoveUpperBody, checked against what each one is supposed to look like.
void TestUpperBody()
{
	const float rad = 0.01745329f;
	const Vec3  up{ 0, 0, 1 }, forward{ 0, 1, 0 }, left = Cross(up, forward);
	Check((AxisAngle(up, 20 * rad) * left).y < -0.3f, "twist takes the left shoulder back");
	Check((AxisAngle(left, 10 * rad) * up).y > 0.1f, "lean goes forward");
	Check((AxisAngle(forward, 8 * rad) * left).z > 0.1f, "shrug lifts the left shoulder");
	// Turning a bone in world space through its parent, as TurnBone does.
	for (int i = 0; i < 2000; ++i) {
		const Mat3 parent = RandRot(), local = RandRot(), turn = AxisAngle(up, R(-0.5f, 0.5f));
		const Mat3 got = parent * (parent.Transpose() * turn * parent * local), want = turn * (parent * local);
		const Vec3 v{ 0.3f, -0.5f, 0.8f };
		Check(Length(got * v - want * v) < 1e-3f, "world turns survive the trip through the parent");
	}
	// No pose may bend the wrist past comfort or bring the hand up against the head or neck.
	for (const Key& k : { keys::kReady, keys::kPull, keys::kSweep, keys::kRest, keys::kCall, keys::kWind, keys::kTorn, keys::kTrail, keys::kBounce, keys::kDrop })
		for (float scale : { 0.92f, 1.0f, 1.08f }) {
			Arm        a = LeftArm({}, forward, scale, k.body);
			const auto p = SolveArm(a, FromKey(k, Facing{}, Vec3{ -17 * scale, 0, 105 * scale }, 46 * scale), 1);
			a.upper.rot = p.upper; a.fore.rot = p.fore; a.hand.rot = p.hand;
			const Xform fo = a.parent * a.upper * a.fore, ha = fo * a.hand;
			const Vec3  tip = ha * (a.middle * 2.0f);
			Check(p.reached, "pose is in reach");
			Check(Dot(Normalize(ha.pos - fo.pos), Normalize(tip - ha.pos)) > 0.7f, "wrist bends less than 45 degrees");
			Check(Length(tip - Vec3{ 0, 4, 126 } * scale) > 32 * scale, "hand stays clear of the head");
			Check(Length(tip - Vec3{ 0, 2, 112 } * scale) > 32 * scale, "hand stays clear of the neck");
		}
	// Fingers on a skeleton with extra bones in between, the way plugin.cpp unpacks them.
	for (int i = 0; i < 2000; ++i) {
		const Arm  a = MakeArm({}, 0, 1, true);
		const Palm palm = MeasurePalm(a);
		const Vec3 bone = Normalize(Vec3{ R(-1, 1), R(-1, 1), R(-1, 1) });
		const Mat3 lie = RotationBetween(bone, Normalize(a.middle));
		const Xform gapA{ RandRot(), {}, 1 }, gapB{ RandRot(), {}, 1 };
		const Xform baseRel{ lie * AxisAngle(AnyPerp(bone), 0.8f), a.middle, 1 }, midRel{ AxisAngle(AnyPerp(bone), 0.9f), bone * 3.0f, 1 }, tipRel{ AxisAngle(AnyPerp(bone), 0.7f), bone * 2.0f, 1 };
		const Finger f = OpenFinger({ baseRel, midRel, tipRel }, palm, 0, 1);
		const Xform  base = gapA * Xform{ gapA.rot.Transpose() * f.base.rot, {}, 1 };
		const Xform  mid = base * gapB * Xform{ gapB.rot.Transpose() * f.mid.rot, {}, 1 };
		Check(Dot(mid.rot * bone, palm.basis * Vec3{ 0, 1, 0 }) > 0.999f, "fingers straighten through extra bones");
	}
	// The body always comes back to rest, at any frame rate.
	for (float fps : { 20.f, 60.f, 240.f }) {
		Performer p;
		for (int i = 0; i < fps * 0.3f; ++i) p.MoveBody(keys::kPull.body, 11, 1 / fps);
		Check(p.out.body.twist > 12 && p.out.body.twist < 23, "pull-back twists the body");
		for (int i = 0; i < fps * 1.0f; ++i) p.MoveBody({}, 9, 1 / fps);
		Check(p.out.body.Size() < 0.5f, "body settles");
	}
}

void TestFingers()
{
	for (int i = 0; i < 5000; ++i) {
		const Arm  a = MakeArm({ 0, 0, 0 }, 0, 1, true);
		const Palm palm = MeasurePalm(a);
		// Curled finger with its bones along local X, to prove no axis is assumed.
		const Vec3 bone = Normalize(Vec3{ R(-1, 1), R(-1, 1), R(-1, 1) });
		const Mat3 lie = RotationBetween(bone, Normalize(a.middle));
		const Vec3 hinge = AnyPerp(bone);
		Finger     f{ { lie * AxisAngle(hinge, R(0, 1.2f)), a.middle, 1 }, { AxisAngle(hinge, R(0, 1.2f)), bone * 3.0f, 1 }, { AxisAngle(hinge, R(0, 1.2f)), bone * 2.0f, 1 } };
		f = OpenFinger(f, palm, 0, 1);
		const Vec3  want = palm.basis * Vec3{ 0, 1, 0 };
		const Xform m = f.base * f.mid, t = m * f.tip;
		Check(Dot(Normalize(m.pos - f.base.pos), want) > 0.999f && Dot(Normalize(t.pos - m.pos), want) > 0.999f && Dot(t.rot * bone, want) > 0.999f, "fingers straighten");
		Check(Ortho(f.base.rot) && Ortho(f.mid.rot) && Ortho(f.tip.rot), "finger rotations stay valid");
	}
}

// Player pushes toward the follower from any angle and speed; once guided, only the steering moves them.
struct Walk { bool took{}, contact{}, missed{}, released{}; float gap{ 99 }, nearest{ 999 }, takeAt{}, pivot{}, past{ -999 }, side{}, seconds{}; };
Walk Guided(float approach, float runSpeed, float walkSpeed, float turnRate, float fps, float scale, bool wall = false, float braking = 250)
{
	HighFive h;
	Walk     r;
	float    lockedYaw = 0;
	const float dt = 1 / fps;
	Vec3  pos{ std::sin(approach) * -700, std::cos(approach) * -700, 0 };
	float heading = approach, speed = 0;
	Input in;
	in.dt = dt; in.playerFree = in.followerFree = true; in.force = true;
	for (float t = 0; t < 14; t += dt) {
		const bool steer = h.Steering();
		Vec3 want{ -pos.x, -pos.y, 0 };
		in.wish = r.released ? Vec3{} : Normalize(want);
		Vec3 go = steer ? h.SteerDirection() : in.wish;
		if (h.GetPhase() < Phase::kOffer || h.follower.out.weight < 0.6f) go = steer ? go : Vec3{};
		if (r.released) go = {};
		const float target = Length(go) < 0.1f ? 0 : steer ? walkSpeed * h.SteerPace() : runSpeed;
		// Slows down as gradually as it does in the game logs, about 250 units per second each second.
		speed += std::clamp(target - speed, -braking * dt, 900 * dt);
		if (Length(go) > 0.1f)
			heading += std::clamp(std::remainder(std::atan2(go.x, go.y) - heading, 6.2831853f), -turnRate * dt, turnRate * dt);
		const Vec3 fwd{ std::sin(heading), std::cos(heading), 0 };
		if (!(wall && steer && t > 0 && Length(pos) < 100)) pos = pos + fwd * (speed * dt);
		r.nearest = std::min(r.nearest, Length(pos));
		const Vec3 face = Normalize(Vec3{ pos.x, pos.y, 0 });
		static Vec3 fface;
		static Turner turner;
		if (t == 0) { fface = Vec3{ face.y, -face.x, 0 }; turner.Reset(); }  // starts side-on
		const float yaw = std::atan2(fface.x, fface.y) + turner.Step(std::remainder(std::atan2(face.x, face.y) - std::atan2(fface.x, fface.y), 6.2831853f), h.FollowerMayTurn(in), dt);
		if (h.GetPhase() >= Phase::kOffer) fface = { std::sin(yaw), std::cos(yaw), 0 };
		if (Length(pos) > 150 && !r.contact) lockedYaw = yaw;
		else r.pivot = std::max(r.pivot, std::fabs(yaw - lockedYaw));
		in.player = Measure(LeftArm(pos, fwd, 1), pos, fwd);
		in.follower = Measure(LeftArm({}, fface, scale), {}, fface);
		in.pathClear = h.GetPlan(in).valid;
		const Event e = h.Update(in);
		const Arm pa = LeftArm(pos, fwd, 1, h.player.out.body), fa = LeftArm({}, fface, scale, h.follower.out.body);
		in.force = false;
		if (h.Steering()) r.seconds += dt;
		if (!steer && h.Steering()) { r.took = true; r.takeAt = Length(pos); }
		if (steer && !h.Steering()) { r.released = true; r.past = Dot(pos, Vec3{ std::sin(approach), std::cos(approach), 0 }); }
		if (e == Event::kMissed) r.missed = true;
		if (e == Event::kContact) {
			r.contact = true;
			r.gap = Length(Apply(pa, SolveArm(pa, h.player.out.goal, h.player.out.weight)).palm - Apply(fa, SolveArm(fa, h.follower.out.goal, h.follower.out.weight)).palm);
		}
	}
	Check(!h.Steering() && !h.Active(), "always ends with control returned");
	return r;
}

void TestGuided()
{
	std::puts("guided: angle run walk turn | took contact gap  nearest past seconds");
	for (float ang : { 0.f, 1.f, 2.5f, -2.f })
		for (float run : { 80.f, 200.f, 370.f, 500.f })
			for (float walk : { 60.f, 80.f, 130.f })
				for (float turn : { 4.f, 8.f, 20.f })
					for (float fps : { 30.f, 60.f, 144.f })
						for (float sc : { 0.92f, 1.f, 1.08f }) {
							const Walk w = Guided(ang, run, walk, turn, fps, sc);
							if (ang == 1.f && fps == 60 && sc == 1.f && walk == 80)
								std::printf("  %4.1f %4.0f %4.0f %4.0f | %d %d  %.2f  %4.0f %4.0f  %.1f\n", ang, run, walk, turn, w.took, w.contact, w.gap, w.nearest, w.past, w.seconds);
							Check(w.took && w.contact && !w.missed, "guided walk connects");
							const Walk hard = Guided(ang, run, walk, turn, fps, sc, false, 900);
							Check(hard.took && hard.contact && !hard.missed && hard.gap < 0.5f, "guided walk connects when braking hard");
							Check(w.gap < 0.5f, "guided palms meet");
							Check(w.pivot < 0.02f, "follower's feet stay planted during the high five");
							Check(w.nearest > 33.0f, "doesn't walk into the follower");
							Check(w.past > 55.0f && w.past < 90.0f, "lets go just past the follower");
						}
	const Walk stuck = Guided(0, 200, 80, 8, 60, 1, true);
	Check(stuck.took && stuck.seconds < 4.0f, "gives control back if something blocks the way");
}

// Plays whole walks through a stand-in for Auto Input Switch, with the mouse moving on every frame.
void TestInput()
{
	for (int held = 0; held < 2; ++held)
		for (int release = -1; release < 40; ++release) {
			WalkStages stages;
			bool gamepadMode = false, wDown = held, sawStick = false, centred = true;
			int  lostMouse = 0;
			for (int frame = 0; frame < 50; ++frame) {
				const bool steering = frame >= 10 && frame < 30;
				const auto stage = stages.Next(steering);
				bool mouse = false, before = gamepadMode;
				auto device = [&](bool pad) { gamepadMode = pad; before = before || pad; };
				if (stage == Stage::kEnd) { device(true); centred = true; }
				// mouse move
				if (RouteEvent({ .mouseMove = true }, stage, false) == Route::kKeep) { mouse = true; device(false); }
				else ++lostMouse;
				// W key: held until the release frame
				if (held && (release < 0 || frame <= release)) {
					const bool up = frame == release;
					const auto r = RouteEvent({ .movementKey = true, .directionKey = true, .pressed = !up }, stage, false);
					if (r == Route::kKeep) wDown = !up;
					if (r == Route::kAsReleased) wDown = false;
					if (r == Route::kAsPressed) wDown = true;
					if (r != Route::kDrop) device(false);
				}
				if (stage == Stage::kStart || stage == Stage::kWalk) { device(true); sawStick = true; centred = false; }
				if (stage == Stage::kEnd) device(false);
				Check(!(mouse && before), "mouse movement never arrives in gamepad mode");
				if (steering) Check(!wDown, "movement keys count as let go during the walk");
			}
			Check(sawStick && centred && !gamepadMode, "ends centred, on keyboard and mouse");
			Check(wDown == (held && release < 0), "W is down afterwards only if it is really held");
			Check(lostMouse <= 20 + 3, "mouse comes straight back");
		}
	Check(RouteEvent({ .mouseMove = true }, Stage::kWalk, true) == Route::kKeep, "gamepad players are left alone");
}

void TestConfig()
{
	Config             c;
	std::istringstream s("[General]\r\nfChance = 0.25 ; note\niRaiseHandKey=0\nfSwingSeconds=junk\nfPalmHeight=999\nsSound = MyClap\nbMessages=0\n");
	ReadConfig(s, c);
	Check(c.play.chance == 0.25f && c.raiseKey == 0 && c.followerKey == 38 && c.play.swingSeconds == 0.42f && c.play.palmHeight == 30 && c.sound == "MyClap" && !c.messages, "ini parsing");

	// Changing settings in the menu must not disturb the rest of the file.
	std::string text = "[General]\r\nfChance = 0.75           ; 0 to 1\r\n  fChanceX = 1\r\nbMessages=1\r\nsSound =";
	SetIniValue(text, "fChance", 0.5f);
	SetIniValue(text, "bMessages", 0);
	SetIniValue(text, "iFollowerKey", 257);
	Check(text == "[General]\r\nfChance = 0.5            ; 0 to 1\r\n  fChanceX = 1\r\nbMessages= 0\r\nsSound =\r\niFollowerKey = 257\r\n", "one value changes, the rest stays");
	for (const char* path : { "../dist/SKSE/Plugins/FollowerHighFive.ini", "dist/SKSE/Plugins/FollowerHighFive.ini" }) {
		std::ifstream file(path, std::ios::binary);
		if (!file)
			continue;
		const std::string original{ std::istreambuf_iterator<char>(file), {} };
		std::istringstream first(original);
		Config             shipped;
		ReadConfig(first, shipped);
		std::string same = original;
		UpdateIni(same, shipped);
		Check(same.size() == original.size() && std::count(same.begin(), same.end(), '\n') == std::count(original.begin(), original.end(), '\n'), "saving unchanged settings keeps the layout");
		shipped.play.chance = 1; shipped.play.cooldownSeconds = 0; shipped.raiseKey = 260; shipped.followerKey = 0; shipped.messages = false; shipped.clapVolume = 0.35f;
		UpdateIni(same, shipped);
		std::istringstream again(same);
		Config             back;
		ReadConfig(again, back);
		Check(back.play.chance == 1 && back.play.cooldownSeconds == 0 && back.raiseKey == 260 && back.followerKey == 0 && !back.messages && back.clapVolume == 0.35f && back.play.laneOffset == shipped.play.laneOffset, "settings survive saving");
	}
}

// The follower is running somewhere when it starts. Returns whether the hands met without a miss.
struct Moving { bool offered{}, contact{}, missed{}, held{ true }, released{}; float offerSpeed{}; };
Moving PastMovingFollower(float run, float turnRate, float braking, float followerSpeed, float followerDir, bool obeys)
{
	HighFive    h;
	Moving      r;
	Turner      turner;
	const float dt = 1 / 60.f;
	Vec3        pos{ 0, -700, 0 }, fpos;
	float       heading = 0, speed = run, fspeed = followerSpeed, fyaw = followerDir;
	bool        done = false;
	Input       in;
	in.dt = dt; in.playerFree = in.followerFree = in.force = true; in.roll = 0.5f;
	for (float t = 0; t < 12; t += dt) {
		const bool steer = h.Steering();
		const Vec3 want = Normalize(Vec3{ fpos.x - pos.x, fpos.y - pos.y, 0 });
		in.wish = done ? Vec3{} : want;
		const Vec3  go = steer ? h.SteerDirection() : in.wish;
		const float target = Length(go) < 0.1f ? 0 : steer ? 123 * h.SteerPace() : run;
		speed += std::clamp(target - speed, -braking * dt, 900 * dt);
		if (Length(go) > 0.1f)
			heading += std::clamp(std::remainder(std::atan2(go.x, go.y) - heading, 6.2831853f), -turnRate * dt, turnRate * dt);
		const Vec3 fwd{ std::sin(heading), std::cos(heading), 0 };
		pos = pos + fwd * (speed * dt);
		if (h.HoldFollower() && obeys)
			fspeed = std::max(0.0f, fspeed - 500 * dt);
		fpos = fpos + Vec3{ std::sin(followerDir), std::cos(followerDir), 0 } * (fspeed * dt);
		if (fspeed < 1)
			fyaw += turner.Step(std::remainder(std::atan2(pos.x - fpos.x, pos.y - fpos.y) - fyaw, 6.2831853f), h.FollowerMayTurn(in), dt);
		const Vec3 ff{ std::sin(fyaw), std::cos(fyaw), 0 };
		in.player = Measure(LeftArm(pos, fwd, 1), pos, fwd);
		in.follower = Measure(LeftArm(fpos, ff, 1), fpos, ff);
		in.followerStill = fspeed < 40;
		in.pathClear = h.GetPlan(in).valid;
		const Event e = h.Update(in);
		in.force = false;
		if (e == Event::kOffered) { r.offered = true; r.offerSpeed = fspeed; }
		r.contact |= e == Event::kContact;
		r.missed |= e == Event::kMissed;
		if (h.Active() && h.GetPhase() != Phase::kFollow && !h.HoldFollower()) r.held = false;
		if (steer && !h.Steering()) done = true;
	}
	r.released = !h.HoldFollower();
	return r;
}

void TestMovingFollower()
{
	for (float run : { 123.f, 200.f, 360.f, 430.f, 500.f }) {
		int runs = 0, hits = 0, misses = 0;
		for (float turn : { 3.f, 5.f, 10.f })
			for (float brake : { 150.f, 250.f, 400.f })
				for (float speed : { 0.f, 120.f, 240.f, 360.f })
					for (int k = 0; k < 12; ++k) {
						const Moving m = PastMovingFollower(run, turn, brake, speed, k * 0.5236f, true);
						++runs; hits += m.contact; misses += m.missed;
						Check(m.offered && m.offerSpeed < 41, "hand goes up once the follower has stopped");
						Check(!m.missed, "no miss when the follower was running");
						Check(m.held && m.released, "follower is held for the high five and let go after");
					}
		std::printf("moving follower, player at %.0f: %d runs, %d met, %d missed\n", run, runs, hits, misses);
	}
	Check(PastMovingFollower(123, 5, 250, 120, 0, false).offered, "still offers if the follower won't stop");
}

// A sprint the way the logs show it: for half a second nothing happens, then it slows quickly.
struct Sprint { bool contact{}, missed{}; float smack{}, gap{ 99 }; };
Sprint SprintIn(float run, float from, float turnRate, float fps)
{
	HighFive    h;
	Sprint      r;
	const float dt = 1 / fps;
	Vec3        pos{ 0, -from, 0 };
	float       heading = 0, speed = run, lag = 0;
	bool        done = false;
	Input       in;
	in.dt = dt; in.playerFree = in.followerFree = in.force = true; in.roll = 0.5f;
	const Vec3 ff{ 0, -1, 0 };
	for (float t = 0; t < 8; t += dt) {
		const bool steer = h.Steering();
		const Vec3 want = Normalize(Vec3{ -pos.x, -pos.y, 0 });
		in.wish = done ? Vec3{} : want;
		const Vec3 go = steer ? h.SteerDirection() : in.wish;
		lag = steer ? lag + dt : 0;
		const float target = steer ? (lag > 0.5f ? 123 * h.SteerPace() : run) : done ? 0 : run;
		speed += std::clamp(target - speed, -450 * dt, 900 * dt);
		if (Length(go) > 0.1f)
			heading += std::clamp(std::remainder(std::atan2(go.x, go.y) - heading, 6.2831853f), -turnRate * dt, turnRate * dt);
		const Vec3 fwd{ std::sin(heading), std::cos(heading), 0 };
		pos = pos + fwd * (speed * dt);
		in.player = Measure(LeftArm(pos, fwd, 1), pos, fwd);
		in.follower = Measure(LeftArm({}, ff, 1), {}, ff);
		in.pathClear = h.GetPlan(in).valid && Length(pos) < 650;
		const Event e = h.Update(in);
		in.force = false;
		r.missed |= e == Event::kMissed;
		if (e == Event::kContact) {
			r.contact = true;
			r.smack = speed;
			const Arm pa = LeftArm(pos, fwd, 1, h.player.out.body), fa = LeftArm({}, ff, 1, h.follower.out.body);
			r.gap = Length(Apply(pa, SolveArm(pa, h.player.out.goal, h.player.out.weight)).palm - Apply(fa, SolveArm(fa, h.follower.out.goal, h.follower.out.weight)).palm);
		}
		if (steer && !h.Steering()) done = true;
	}
	return r;
}

void TestSprint()
{
	for (float from : { 300.f, 350.f, 400.f, 500.f, 700.f, 950.f }) {
		int   runs = 0, hits = 0, misses = 0;
		float smack = 0;
		for (float run : { 430.f, 465.f, 500.f })
			for (float turn : { 3.f, 5.f, 10.f })
				for (float fps : { 30.f, 60.f, 144.f }) {
					const Sprint s = SprintIn(run, from, turn, fps);
					++runs; hits += s.contact; misses += s.missed; smack += s.smack;
					if (from >= 350) {
						Check(s.contact && !s.missed, "sprint connects");
						Check(s.gap < 0.5f, "sprint palms meet");
					}
				}
		std::printf("sprint, hand asked for %.0f units away: %d of %d met, %d missed, average speed at the smack %.0f\n", from, hits, runs, misses, smack / runs);
	}
}

// The player raises a hand and the follower walks over, the way plugin.cpp drives them.
struct Called { bool raised{}, contact{}, missed{}, ignored{}, over{}; float gap{ 99 }, nearest{ 999 }, seconds{}; };
Called CallOver(float from, float angle, float playerSpeed, float walk, float run, float fps, bool comes = true, float cancelAt = -1)
{
	HighFive    h;
	Called      r;
	const float dt = 1 / fps;
	Vec3        pos, fpos{ std::sin(angle) * from, std::cos(angle) * from, 0 };
	const Vec3  fwd{ 0, 1, 0 };
	float       speed = 0;
	Vec3        ff = Normalize(pos - fpos);
	Input       in;
	in.dt = dt; in.playerFree = in.followerFree = in.call = true; in.roll = 0.5f;
	for (float t = 0; t < 22; t += dt) {
		pos = pos + fwd * (playerSpeed * dt);
		const Vec3  to = Vec3{ pos.x - fpos.x, pos.y - fpos.y, 0 };
		const float target = comes && h.ComeOver() ? (Length(to) > 230 ? run : walk) : 0;
		speed += std::clamp(target - speed, -500 * dt, 600 * dt);
		if (speed > 1)
			ff = Normalize(Lerp(ff, Normalize(to), std::min(1.0f, dt * 8)));
		fpos = fpos + ff * (speed * dt);
		in.player = Measure(LeftArm(pos, fwd, 1), pos, fwd);
		in.follower = Measure(LeftArm(fpos, ff, 1), fpos, ff);
		in.followerStill = speed < 40;
		if (cancelAt > 0 && t >= cancelAt) { in.call = true; cancelAt = -1; }
		const Event e = h.Update(in);
		in.call = false;
		Check(!h.Steering(), "a raised hand never takes over the controls");
		r.raised |= h.player.out.weight > 0.9f;
		if (!r.contact)
			r.nearest = std::min(r.nearest, Length(to));
		r.missed |= e == Event::kMissed;
		r.ignored |= e == Event::kIgnored;
		if (e == Event::kContact) {
			r.contact = true;
			r.seconds = t;
			const Arm pa = LeftArm(pos, fwd, 1, h.player.out.body), fa = LeftArm(fpos, ff, 1, h.follower.out.body);
			r.gap = Length(Apply(pa, SolveArm(pa, h.player.out.goal, h.player.out.weight)).palm - Apply(fa, SolveArm(fa, h.follower.out.goal, h.follower.out.weight)).palm);
		}
	}
	r.over = !h.Active() && h.GetPhase() == Phase::kIdle && !h.ComeOver() && !h.HoldFollower();
	return r;
}

void TestCall()
{
	int runs = 0, hits = 0;
	float nearest = 999;
	for (float from : { 90.f, 150.f, 300.f, 600.f, 900.f })
		for (float angle : { -1.1f, -0.6f, 0.f, 0.6f, 1.1f })
			for (float mine : { 0.f, 40.f })
				for (float walk : { 80.f, 126.f, 180.f })
					for (float fps : { 30.f, 60.f, 144.f }) {
						const Called c = CallOver(from, angle, mine * (std::fabs(angle) < 0.1f ? 1 : 0), walk, 360, fps);
						++runs; hits += c.contact; nearest = std::min(nearest, c.nearest);
						Check(c.raised && c.contact && !c.missed, "follower comes over and the hands meet");
						Check(c.gap < 0.5f, "palms meet when called over");
						Check(c.nearest > 40, "follower stops short of the player");
						Check(c.over, "everything is released afterwards");
					}
	std::printf("called over: %d of %d met, closest the bodies came %.0f\n", hits, runs, nearest);
	const Called alone = CallOver(600, 0, 0, 126, 360, 60, false);
	Check(alone.ignored && !alone.contact && alone.over, "hand goes down if nobody comes");
	const Called quit = CallOver(900, 0, 0, 126, 360, 60, true, 1.0f);
	Check(!quit.contact && !quit.missed && quit.over, "pressing again lowers the hand");
}

int main()
{
	TestIK();
	TestSequence();
	TestUpperBody();
	TestFingers();
	TestGuided();
	TestMovingFollower();
	TestSprint();
	TestCall();
	TestInput();
	TestConfig();
	std::printf("%d checks, %d failed\n", checks, fails);
	return fails != 0;
}
