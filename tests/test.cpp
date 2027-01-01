// Runs without the game: g++ -std=c++20 -I../src test.cpp && ./a.out
#include "../src/HighFiveConfig.h"
#include "../src/InputRoute.h"
#include <cstdio>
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
		if (r.offered && h.follower.weight > 0.95f && y < stopAt)
			y += speed * dt;
		if (h.GetPhase() >= Phase::kSwing && y < stopAt)
			y += (r.offered && h.follower.weight > 0.95f) ? 0 : speed * dt;
		const float bob = std::sin(t * 12) * 1.5f;
		Arm pa = MakeArm({ 17, y, 105 + bob + dz }, 0, 1, false);
		Arm fa = MakeArm({ side - 17 * followerScale, 0, 105 * followerScale }, 3.14159265f, followerScale, false);
		auto body = [](const Arm& a, Vec3 feet, Vec3 fwd) {
			return Body{ (a.parent * a.upper).pos, feet, fwd, ArmReach(a), Length(MeasurePalm(a).centre) * a.parent.scale };
		};
		Input in;
		in.dt = dt; in.playerInCombat = fight; in.playerFree = in.followerFree = !fight;
		in.player = body(pa, { 0, y, dz }, { 0, 1, 0 });
		in.follower = body(fa, { side, 0, 0 }, { 0, -1, 0 });
		const Event e = h.Update(in);
		const auto  P = Apply(pa, SolveArm(pa, h.player.goal, h.player.weight));
		const auto  F = Apply(fa, SolveArm(fa, h.follower.goal, h.follower.weight));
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
			r.endWeight = h.player.weight + h.follower.weight;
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
Walk Guided(float approach, float runSpeed, float walkSpeed, float turnRate, float fps, float scale, bool wall = false)
{
	HighFive h;
	Walk     r;
	float    lockedYaw = 0;
	const float dt = 1 / fps;
	Vec3  pos{ std::sin(approach) * -400, std::cos(approach) * -400, 0 };
	float heading = approach, speed = 0;
	Input in;
	in.dt = dt; in.playerFree = in.followerFree = true; in.force = true;
	for (float t = 0; t < 14; t += dt) {
		const bool steer = h.Steering();
		Vec3 want{ -pos.x, -pos.y, 0 };
		in.wish = r.released ? Vec3{} : Normalize(want);
		Vec3 go = steer ? h.SteerDirection() : in.wish;
		if (h.GetPhase() < Phase::kOffer || h.follower.weight < 0.95f) go = steer ? go : Vec3{};
		if (r.released) go = {};
		const float target = Length(go) < 0.1f ? 0 : steer ? walkSpeed : runSpeed;
		speed += std::clamp(target - speed, -900 * dt, 900 * dt);
		if (Length(go) > 0.1f)
			heading += std::clamp(std::remainder(std::atan2(go.x, go.y) - heading, 6.2831853f), -turnRate * dt, turnRate * dt);
		const Vec3 fwd{ std::sin(heading), std::cos(heading), 0 };
		if (!(wall && steer && t > 0 && Length(pos) < 100)) pos = pos + fwd * (speed * dt);
		r.nearest = std::min(r.nearest, Length(pos));
		const Vec3 face = Normalize(Vec3{ pos.x, pos.y, 0 });
		auto rig = [&](Vec3 at, Vec3 f, float s) { return MakeArm(at + Cross(f, { 0, 0, 1 }) * (17 * s) + Vec3{ 0, 0, 105 * s }, -std::atan2(f.x, f.y), s, false); };
		static Vec3 fface;
		static Turner turner;
		if (t == 0) { fface = Vec3{ face.y, -face.x, 0 }; turner.Reset(); }  // starts side-on
		const float yaw = std::atan2(fface.x, fface.y) + turner.Step(std::remainder(std::atan2(face.x, face.y) - std::atan2(fface.x, fface.y), 6.2831853f), h.FollowerMayTurn(in), dt);
		if (h.GetPhase() >= Phase::kOffer) fface = { std::sin(yaw), std::cos(yaw), 0 };
		if (h.Steering()) r.pivot = std::max(r.pivot, std::fabs(yaw - lockedYaw));
		else if (!r.released) lockedYaw = yaw;
		const Arm pa = rig(pos, fwd, 1), fa = rig({}, fface, scale);
		auto body = [](const Arm& a, Vec3 feet, Vec3 f) { return Body{ (a.parent * a.upper).pos, feet, f, ArmReach(a), Length(MeasurePalm(a).centre) * a.parent.scale }; };
		in.player = body(pa, pos, fwd);
		in.follower = body(fa, {}, fface);
		in.pathClear = h.GetPlan(in).valid;
		const Event e = h.Update(in);
		in.force = false;
		if (h.Steering()) r.seconds += dt;
		if (!steer && h.Steering()) { r.took = true; r.takeAt = Length(pos); }
		if (steer && !h.Steering()) { r.released = true; r.past = Dot(pos, Vec3{ std::sin(approach), std::cos(approach), 0 }); }
		if (e == Event::kMissed) r.missed = true;
		if (e == Event::kContact) {
			r.contact = true;
			r.gap = Length(Apply(pa, SolveArm(pa, h.player.goal, h.player.weight)).palm - Apply(fa, SolveArm(fa, h.follower.goal, h.follower.weight)).palm);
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
							Check(w.gap < 0.5f, "guided palms meet");
							Check(w.pivot < 0.02f, "follower's feet stay planted during the high five");
							Check(w.nearest > 33.0f, "doesn't walk into the follower");
							Check(w.past > 55.0f && w.past < 90.0f, "lets go just past the follower");
						}
	const Walk stuck = Guided(0, 200, 80, 8, 60, 1, true);
	Check(stuck.took && stuck.seconds < 2.0f, "gives control back if something blocks the way");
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
	std::istringstream s("[General]\r\nfChance = 0.25 ; note\niTestKey=0\nfSwingSeconds=junk\nfPalmHeight=999\nsSound = MyClap\nbMessages=0\n");
	ReadConfig(s, c);
	Check(c.play.chance == 0.25f && c.testKey == 0 && c.play.swingSeconds == 0.40f && c.play.palmHeight == 30 && c.sound == "MyClap" && !c.messages, "ini parsing");
}

int main()
{
	TestIK();
	TestSequence();
	TestFingers();
	TestGuided();
	TestInput();
	TestConfig();
	std::printf("%d checks, %d failed\n", checks, fails);
	return fails != 0;
}
