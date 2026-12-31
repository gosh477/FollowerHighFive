// Runs without the game: g++ -std=c++20 -I../src test.cpp && ./a.out
#include "../src/HighFiveConfig.h"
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
	TestConfig();
	std::printf("%d checks, %d failed\n", checks, fails);
	return fails != 0;
}
