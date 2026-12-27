#include "precompiled.h"
#include "ktp_rewind.h"
#include "ktp_nettelemetry.h"
#include "rehlds_tests_shared.h"
#include "cppunitlite/TestHarness.h"

void* EXT_FUNC Rehlds_GetPluginApi(const char *name);

extern bool g_ktp_profiling_enabled;

static client_t s_rw_clients[3];
static client_frame_t s_rw_frames[MULTIPLAYER_BACKUP];
static int s_rw_allow = 1;

static int RW_AllowLagCompensation(void)
{
	return s_rw_allow;
}

// A two-slot server with one active shooter in slot 1, and every engine global
// SV_SetupMove reads put back afterwards so no other test inherits it.
class KtpRewindFixture
{
public:
	KtpRewindFixture()
	{
		m_clients = g_psvs.clients;
		m_maxclients = g_psvs.maxclients;
		m_backup = SV_UPDATE_BACKUP;
		m_mask = SV_UPDATE_MASK;
		m_unlag = sv_unlag.value;
		m_maxunlag = sv_maxunlag.value;
		m_push = sv_unlagpush.value;
		m_estimator = sv_unlag_estimator.value;
		m_percmd = sv_unlag_percmd.value;
		m_realtime = realtime;
		m_frame_gap = g_ktp_frame_gap;
		m_allow = gEntityInterface.pfnAllowLagCompensation;
		m_record = g_ktp_rewind;
		m_nofind = nofind;

		Q_memset(s_rw_clients, 0, sizeof(s_rw_clients));
		Q_memset(s_rw_frames, 0, sizeof(s_rw_frames));
		g_psvs.clients = s_rw_clients;
		g_psvs.maxclients = 2;
		SV_UPDATE_BACKUP = MULTIPLAYER_BACKUP;
		SV_UPDATE_MASK = MULTIPLAYER_BACKUP - 1;
		sv_unlag.value = 1.0f;
		sv_maxunlag.value = 0.3f;
		sv_unlagpush.value = 0.0f;
		sv_unlag_estimator.value = 0.0f;
		sv_unlag_percmd.value = 0.0f;
		realtime = 100.0;
		g_ktp_frame_gap = 0.0025;
		s_rw_allow = 1;
		gEntityInterface.pfnAllowLagCompensation = &RW_AllowLagCompensation;

		cl = &s_rw_clients[1];
		cl->active = TRUE;
		cl->lw = TRUE;
		cl->lc = TRUE;
		cl->frames = s_rw_frames;
		cl->latency = 0.1f;
		cl->lastcmd.lerp_msec = 50;
		cl->next_messageinterval = 0.01;
		cl->netchan.outgoing_sequence = 200;
		cl->netchan.incoming_sequence = 77;
		History(true);

		// A stale record from some other packet, so a write that did not happen shows.
		g_ktp_rewind.slot = 0;
		g_ktp_rewind.sequence = 5;
		g_ktp_rewind.open = FALSE;
		g_ktp_rewind.sample.flags = 0x7fu;
		g_ktp_rewind.sample.depth_ms = 1234.0f;
		g_ktp_rewind.sample.want_ms = 1234.0f;
		g_ktp_rewind.frame_gap_us = 1234.0f;
	}

	~KtpRewindFixture()
	{
		g_psvs.clients = m_clients;
		g_psvs.maxclients = m_maxclients;
		SV_UPDATE_BACKUP = m_backup;
		SV_UPDATE_MASK = m_mask;
		sv_unlag.value = m_unlag;
		sv_maxunlag.value = m_maxunlag;
		sv_unlagpush.value = m_push;
		sv_unlag_estimator.value = m_estimator;
		sv_unlag_percmd.value = m_percmd;
		realtime = m_realtime;
		g_ktp_frame_gap = m_frame_gap;
		gEntityInterface.pfnAllowLagCompensation = m_allow;
		g_ktp_rewind = m_record;
		nofind = m_nofind;
	}

	// reachable: one frame per 10 ms back from realtime, so any target inside the
	// backup window is found. Otherwise every frame is at realtime and none is old
	// enough, which is the history-miss exit.
	void History(bool reachable)
	{
		for (int i = 0; i < SV_UPDATE_BACKUP; i++)
		{
			client_frame_t *f = &cl->frames[SV_UPDATE_MASK & (cl->netchan.outgoing_sequence + ~i)];
			f->senttime = reachable ? realtime - 0.01 * (i + 1) : realtime;
			f->entities.num_entities = 0;
		}
	}

	unsigned int Setup()
	{
		SV_SetupMove(cl);
		return g_ktp_rewind.sample.flags;
	}

	client_t *cl;

private:
	client_t *m_clients;
	int m_maxclients;
	int m_backup;
	int m_mask;
	float m_unlag;
	float m_maxunlag;
	float m_push;
	float m_estimator;
	float m_percmd;
	double m_realtime;
	double m_frame_gap;
	int (*m_allow)(void);
	ktp_rewind_record_t m_record;
	qboolean m_nofind;
};

static void CheckOwnedOpen(const char *exit_name)
{
	CHECK(exit_name, g_ktp_rewind.open);
	LONGS_EQUAL(exit_name, 1, g_ktp_rewind.slot);
	LONGS_EQUAL(exit_name, 77, g_ktp_rewind.sequence);
	DOUBLES_EQUAL(exit_name, 2500.0, g_ktp_rewind.frame_gap_us, 0.01);
}

TEST(EveryExitWritesTheRecord, KtpRewind, 1000)
{
	{
		KtpRewindFixture f;
		s_rw_allow = 0;
		UINT32_EQUALS("game DLL refused lag compensation", 0u, f.Setup());
		CheckOwnedOpen("game DLL refused lag compensation");
	}
	{
		KtpRewindFixture f;
		sv_unlag.value = 0.0f;
		UINT32_EQUALS("sv_unlag 0", 0u, f.Setup());
		CheckOwnedOpen("sv_unlag 0");
	}
	{
		KtpRewindFixture f;
		f.cl->lw = FALSE;
		UINT32_EQUALS("cl_lw 0", 0u, f.Setup());
		CheckOwnedOpen("cl_lw 0");
	}
	{
		KtpRewindFixture f;
		f.cl->lc = FALSE;
		UINT32_EQUALS("cl_lc 0", 0u, f.Setup());
		CheckOwnedOpen("cl_lc 0");
	}
	{
		KtpRewindFixture f;
		g_psvs.maxclients = 1;
		UINT32_EQUALS("single player", 0u, f.Setup());
		CheckOwnedOpen("single player");
	}
	{
		KtpRewindFixture f;
		f.cl->active = FALSE;
		UINT32_EQUALS("inactive client", 0u, f.Setup());
		CheckOwnedOpen("inactive client");
	}
	{
		KtpRewindFixture f;
		SV_UPDATE_BACKUP = 0;
		UINT32_EQUALS("no backup frames", KTP_REWIND_ATTEMPTED, f.Setup());
		CheckOwnedOpen("no backup frames");
		DOUBLES_EQUAL("no backup frames still has a target", 150.0, g_ktp_rewind.sample.depth_ms, 0.01);
	}
	{
		KtpRewindFixture f;
		f.History(false);
		UINT32_EQUALS("history miss", KTP_REWIND_ATTEMPTED, f.Setup());
		CheckOwnedOpen("history miss");
		DOUBLES_EQUAL("history miss still has a target", 150.0, g_ktp_rewind.sample.depth_ms, 0.01);
	}
	{
		KtpRewindFixture f;
		UINT32_EQUALS("reached", KTP_REWIND_ATTEMPTED | KTP_REWIND_REACHED, f.Setup());
		CheckOwnedOpen("reached");
		DOUBLES_EQUAL("latency + interp", 150.0, g_ktp_rewind.sample.depth_ms, 0.01);
	}
}

TEST(RestoreMoveClosesOnBothPaths, KtpRewind, 1000)
{
	{
		KtpRewindFixture f;
		s_rw_allow = 0;
		f.Setup();
		CHECK("control: not-attempted path set nofind", nofind);
		CHECK("control: open before restore", g_ktp_rewind.open);
		SV_RestoreMove(f.cl);
		CHECK("nofind path left the record open", !g_ktp_rewind.open);
	}
	{
		KtpRewindFixture f;
		f.Setup();
		CHECK("control: rewound path cleared nofind", !nofind);
		CHECK("control: open before restore", g_ktp_rewind.open);
		SV_RestoreMove(f.cl);
		CHECK("restore path left the record open", !g_ktp_rewind.open);
	}
}

TEST(GetCurrentRefusesClosedAndForeign, KtpRewind, 1000)
{
	KtpRewindFixture f;
	ktp_rewind_sample_t out;

	CHECK("stale closed record was readable", !KTP_RewindGetCurrent(0, &out));

	f.Setup();
	Q_memset(&out, 0, sizeof(out));
	CHECK("owner could not read its own record", KTP_RewindGetCurrent(1, &out));
	UINT32_EQUALS("sample flags", g_ktp_rewind.sample.flags, out.flags);
	DOUBLES_EQUAL("sample depth", 150.0, out.depth_ms, 0.01);
	CHECK("another slot read the owner's record", !KTP_RewindGetCurrent(0, &out));
	CHECK("an out-of-range slot read the record", !KTP_RewindGetCurrent(-1, &out));
	CHECK("a NULL out was accepted", !KTP_RewindGetCurrent(1, NULL));

	SV_RestoreMove(f.cl);
	CHECK("a closed record was readable", !KTP_RewindGetCurrent(1, &out));

	// The plugin API hands out this same function under its versioned name.
	KTP_RewindRegisterApi();
	ktp_rewind_api_v1_t *api = (ktp_rewind_api_v1_t *)Rehlds_GetPluginApi(KTP_REWIND_API_V1);
	CHECK("ktp_rewind_v1 is not registered", api == &g_ktp_rewind_api_v1);
	UINT32_EQUALS("api size", (uint32)sizeof(ktp_rewind_api_v1_t), api->size);
	CHECK("api GetCurrent is not the engine's", api->GetCurrent == &KTP_RewindGetCurrent);
}

TEST(TargetShiftReadsTheOpenRewind, KtpRewind, 1000)
{
	KtpRewindFixture f;
	float units = -1.0f;

	CHECK("a closed record gave a shift", !KTP_RewindGetTargetShift(1, 0, &units));

	// No entities in the fixture's frames: SV_SetupMove zeroed truepositions and moved nobody.
	f.Setup();
	CHECK("owner could not read a shift", KTP_RewindGetTargetShift(1, 0, &units));
	DOUBLES_EQUAL("an unmoved target", 0.0, units, 0.0001);

	// A target the rewind moved: 3-4-12 is 13 units.
	sv_adjusted_positions_t *pos = &truepositions[0];
	pos->active = 1;
	pos->needrelink = 1;
	pos->oldorg[0] = 100.0f; pos->oldorg[1] = 200.0f; pos->oldorg[2] = 36.0f;
	pos->neworg[0] = 103.0f; pos->neworg[1] = 204.0f; pos->neworg[2] = 48.0f;
	CHECK("moved target refused", KTP_RewindGetTargetShift(1, 0, &units));
	DOUBLES_EQUAL("moved target", 13.0, units, 0.0001);

	// needrelink clear: neworg was filled but equals the present position, nothing moved.
	pos->needrelink = 0;
	KTP_RewindGetTargetShift(1, 0, &units);
	DOUBLES_EQUAL("stored but not moved", 0.0, units, 0.0001);
	pos->needrelink = 1;

	CHECK("another shooter read the shift", !KTP_RewindGetTargetShift(0, 0, &units));
	CHECK("a negative target was accepted", !KTP_RewindGetTargetShift(1, -1, &units));
	CHECK("a target past the slots was accepted", !KTP_RewindGetTargetShift(1, MAX_CLIENTS, &units));
	CHECK("a NULL out was accepted", !KTP_RewindGetTargetShift(1, 0, NULL));

	SV_RestoreMove(f.cl);
	CHECK("a closed record gave a shift after restore", !KTP_RewindGetTargetShift(1, 0, &units));
	Q_memset(truepositions, 0, sizeof(truepositions));

	KTP_RewindRegisterApi();
	ktp_rewind_shift_api_v1_t *api = (ktp_rewind_shift_api_v1_t *)Rehlds_GetPluginApi(KTP_REWIND_SHIFT_API_V1);
	CHECK("ktp_rewind_shift_v1 is not registered", api == &g_ktp_rewind_shift_api_v1);
	UINT32_EQUALS("api size", (uint32)sizeof(ktp_rewind_shift_api_v1_t), api->size);
	CHECK("api GetTargetShift is not the engine's", api->GetTargetShift == &KTP_RewindGetTargetShift);
}

// The gap belongs to the frame running the packet, whatever the rewind did: a shot
// that was not compensated still waited out the same frame.
TEST(FrameGapReadsTheOpenRewind, KtpRewind, 1000)
{
	KtpRewindFixture f;
	float gap = -1.0f;

	CHECK("a closed record gave a frame gap", !KTP_RewindGetFrameGap(1, &gap));

	f.Setup();
	CHECK("owner could not read the frame gap", KTP_RewindGetFrameGap(1, &gap));
	DOUBLES_EQUAL("frame gap in us", 2500.0, gap, 0.01);
	CHECK("another slot read the frame gap", !KTP_RewindGetFrameGap(0, &gap));
	CHECK("a NULL out was accepted", !KTP_RewindGetFrameGap(1, NULL));
	SV_RestoreMove(f.cl);

	// Past host_frametime's 0.25 s clamp: the record keeps the real gap.
	g_ktp_frame_gap = 0.4;
	f.Setup();
	KTP_RewindGetFrameGap(1, &gap);
	DOUBLES_EQUAL("unclamped gap", 400000.0, gap, 1.0);

	s_rw_allow = 0;
	g_ktp_frame_gap = 0.0007;
	f.Setup();
	CHECK("a not-attempted rewind had no frame gap", KTP_RewindGetFrameGap(1, &gap));
	DOUBLES_EQUAL("not-attempted gap", 700.0, gap, 0.01);
	SV_RestoreMove(f.cl);
	CHECK("a closed record gave a frame gap after restore", !KTP_RewindGetFrameGap(1, &gap));

	KTP_RewindRegisterApi();
	ktp_rewind_frame_api_v1_t *api = (ktp_rewind_frame_api_v1_t *)Rehlds_GetPluginApi(KTP_REWIND_FRAME_API_V1);
	CHECK("ktp_rewind_frame_v1 is not registered", api == &g_ktp_rewind_frame_api_v1);
	UINT32_EQUALS("api size", (uint32)sizeof(ktp_rewind_frame_api_v1_t), api->size);
	CHECK("api GetFrameGap is not the engine's", api->GetFrameGap == &KTP_RewindGetFrameGap);
}

TEST(BitsMatchTheirInputs, KtpRewind, 1000)
{
	{
		KtpRewindFixture f;
		f.cl->latency = 0.5f;
		unsigned int flags = f.Setup();
		CHECK("over sv_maxunlag is not clamped", flags & KTP_REWIND_CLAMPED);
		CHECK("0.5 s set hardcap", !(flags & KTP_REWIND_HARDCAP));
		DOUBLES_EQUAL("clamped depth", 350.0, g_ktp_rewind.sample.depth_ms, 0.01);
		DOUBLES_EQUAL("pre-clamp want", 550.0, g_ktp_rewind.sample.want_ms, 0.01);
	}
	{
		// The engine compares with >=, so a shot exactly at the ceiling is clamped by 0.
		KtpRewindFixture f;
		f.cl->latency = 0.25f;
		sv_maxunlag.value = 0.25f;
		unsigned int flags = f.Setup();
		CHECK("at the ceiling is not clamped", flags & KTP_REWIND_CLAMPED);
		DOUBLES_EQUAL("zero excess", 0.0, g_ktp_rewind.sample.want_ms - g_ktp_rewind.sample.depth_ms, 0.01);
	}
	{
		KtpRewindFixture f;
		f.cl->latency = 2.0f;
		unsigned int flags = f.Setup();
		CHECK("over 1.5 s is not hardcap", flags & KTP_REWIND_HARDCAP);
		CHECK("over 1.5 s is not clamped", flags & KTP_REWIND_CLAMPED);
		DOUBLES_EQUAL("want is the capped floor", 1550.0, g_ktp_rewind.sample.want_ms, 0.01);
	}
	{
		KtpRewindFixture f;
		f.cl->latency = 0.5f;
		sv_maxunlag.value = 0.0f;
		unsigned int flags = f.Setup();
		CHECK("sv_maxunlag 0 clamped", !(flags & KTP_REWIND_CLAMPED));
		DOUBLES_EQUAL("unclamped depth", 550.0, g_ktp_rewind.sample.depth_ms, 0.01);
	}
	{
		KtpRewindFixture f;
		sv_unlagpush.value = 1.0f;
		unsigned int flags = f.Setup();
		CHECK("push past realtime is not pushed", flags & KTP_REWIND_PUSHED);
		DOUBLES_EQUAL("pushed depth is 0", 0.0, g_ktp_rewind.sample.depth_ms, 0.001);
		DOUBLES_EQUAL("pushed want is 0", 0.0, g_ktp_rewind.sample.want_ms, 0.001);
	}
	{
		KtpRewindFixture f;
		sv_unlagpush.value = 0.05f;
		CHECK("a push that stays behind realtime set pushed", !(f.Setup() & KTP_REWIND_PUSHED));
	}
	{
		KtpRewindFixture f;
		f.cl->lastcmd.lerp_msec = 150;
		CHECK("interp over 0.1 s is not adjusted", f.Setup() & KTP_REWIND_INTERP_ADJUSTED);
		DOUBLES_EQUAL("capped interp", 200.0, g_ktp_rewind.sample.depth_ms, 0.01);
	}
	{
		KtpRewindFixture f;
		f.cl->lastcmd.lerp_msec = 5;
		CHECK("interp under the update interval is not adjusted", f.Setup() & KTP_REWIND_INTERP_ADJUSTED);
		DOUBLES_EQUAL("floored interp", 110.0, g_ktp_rewind.sample.depth_ms, 0.01);
	}
	{
		KtpRewindFixture f;
		CHECK("a compliant interp was adjusted", !(f.Setup() & KTP_REWIND_INTERP_ADJUSTED));
	}
	{
		KtpRewindFixture f;
		sv_unlag_estimator.value = 1.0f;
		CHECK("estimator on is not flagged", f.Setup() & KTP_REWIND_ESTIMATOR);
		s_rw_allow = 0;
		UINT32_EQUALS("estimator bit on a not-attempted packet", KTP_REWIND_ESTIMATOR, f.Setup());
	}
	{
		KtpRewindFixture f;
		CHECK("estimator off is flagged", !(f.Setup() & KTP_REWIND_ESTIMATOR));
	}
}

TEST(WantEqualsDepthUnlessClamped, KtpRewind, 1000)
{
	static const float latencies[] = { 0.0f, 0.013f, 0.1f, 0.2999f, 0.3f, 0.3001f, 0.75f, 1.5f, 3.0f };
	static const short lerps[] = { 0, 5, 33, 100, 250 };
	static const float pushes[] = { 0.0f, 0.02f, 2.0f };
	int unclamped = 0;
	int clamped_apart = 0;

	for (size_t l = 0; l < sizeof(latencies) / sizeof(latencies[0]); l++)
	for (size_t i = 0; i < sizeof(lerps) / sizeof(lerps[0]); i++)
	for (size_t p = 0; p < sizeof(pushes) / sizeof(pushes[0]); p++)
	{
		KtpRewindFixture f;
		f.cl->latency = latencies[l];
		f.cl->lastcmd.lerp_msec = lerps[i];
		sv_unlagpush.value = pushes[p];
		unsigned int flags = f.Setup();
		const ktp_rewind_sample_t &s = g_ktp_rewind.sample;

		if (!(flags & KTP_REWIND_CLAMPED))
		{
			CHECK("want differs from depth without a clamp", Q_memcmp(&s.want_ms, &s.depth_ms, sizeof(float)) == 0);
			unclamped++;
		}
		else if (s.want_ms > s.depth_ms)
		{
			clamped_apart++;
		}
		CHECK("want below depth", s.want_ms >= s.depth_ms);
	}

	CHECK("sweep never left the clamp", unclamped > 0);
	CHECK("sweep never separated want from depth", clamped_apart > 0);
}

// ---- sv_unlag_percmd: whole move packets through the real SV_ParseMove ----

// The target walks along x at this speed and is at 0 now, so where a command sees it
// says how far back that command's world was.
static const float PC_SPEED = 200.0f;
static const float PC_BASE_MS = 150.0f; // latency 100 + interp 50
static const float PC_TRUE_Y = 40.0f;

struct pc_seen_t
{
	float depth_ms;       // from the target's position, not from the record
	float sample_ms;
	unsigned int flags;
	unsigned short buttons;
	float pm_x;           // where player movement collides with the target
};

static edict_t s_pc_edicts[4];
static pc_seen_t s_pc_seen[128];
static int s_pc_ran;
static int s_pc_links;
static int s_pc_deactivate_shooter_at;
static int s_pc_move_target_at;
static entity_state_t s_pc_pair[MULTIPLAYER_BACKUP][2];

enum pc_callback_t
{
	PC_IN_NONE,
	PC_IN_CMDSTART,
	PC_IN_PRETHINK,
	PC_IN_THINK,
	PC_IN_PHYSENT,
	PC_IN_PMMOVE,
	PC_IN_TOUCH,
	PC_IN_POSTTHINK,
	PC_IN_CMDEND,
	PC_IN_COUNT
};

// The callback, and the command it belongs to, that acts on the client being run.
static pc_callback_t s_pc_act_in;
static int s_pc_act_at;
static void (*s_pc_act)(void);
static int s_pc_acted;
static int s_pc_started;
static int s_pc_after_drop;
static bool s_pc_physent_before_player;
static int s_pc_physents;
static bool s_pc_play_sounds;
static int s_pc_sounds;
static int s_pc_sounds_not_from_player;
// Bytes one sound added to each client.
static int s_pc_sound_bytes[3];

static void PC_Act(pc_callback_t where)
{
	if (!host_client->edict && where != PC_IN_CMDEND)
		s_pc_after_drop++;

	if (where != s_pc_act_in || s_pc_ran != s_pc_act_at || s_pc_acted)
		return;

	s_pc_acted++;
	s_pc_act();
}

static void PC_Drop(void) { SV_DropClient(host_client, FALSE, "test"); }
static void PC_LwOff(void) { host_client->lw = FALSE; }
static void PC_LcOff(void) { host_client->lc = FALSE; }
static void PC_Deactivate(void) { host_client->active = FALSE; }
static void PC_UnlagOff(void) { sv_unlag.value = 0.0f; }
static void PC_Disallow(void) { s_rw_allow = 0; }

static void PC_SetAbsBox(edict_t *e)
{
	for (int i = 0; i < 3; i++)
	{
		e->v.absmin[i] = e->v.origin[i] - 16.0f;
		e->v.absmax[i] = e->v.origin[i] + 16.0f;
	}
	if (e == &s_pc_edicts[1])
		s_pc_links++;
}

static bool PC_AllowPhysent(IRehldsHook_SV_AllowPhysent *chain, edict_t *check, edict_t *player)
{
	s_pc_physents++;
	// After a drop too, so a walk that goes on is counted.
	if (!host_client->edict || !s_pc_physent_before_player || check->area.next == &player->area)
		PC_Act(PC_IN_PHYSENT);
	return chain->callNext(check, player);
}

static void PC_StartSound(IRehldsHook_SV_StartSound *chain, int recipients, edict_t *entity, int channel,
	const char *sample, int volume, float attenuation, int flags, int pitch)
{
	s_pc_sounds++;
	if (entity != &s_pc_edicts[2])
	{
		// Not passed on: the engine reads the entity.
		s_pc_sounds_not_from_player++;
		return;
	}

	int before[3];
	for (int i = 0; i < 3; i++)
		before[i] = s_rw_clients[i].netchan.message.cursize;
	chain->callNext(recipients, entity, channel, sample, volume, attenuation, flags, pitch);
	for (int i = 0; i < 3; i++)
		s_pc_sound_bytes[i] = s_rw_clients[i].netchan.message.cursize - before[i];
}

static void PC_CmdStart(const edict_t *, const usercmd_t *cmd, unsigned int)
{
	pc_seen_t *s = &s_pc_seen[s_pc_ran];
	s->depth_ms = -s_pc_edicts[1].v.origin[0] / PC_SPEED * 1000.0f;
	s->sample_ms = g_ktp_rewind.sample.depth_ms;
	s->flags = g_ktp_rewind.sample.flags;
	s->buttons = cmd->buttons;
	s_pc_started++;
	// Due after PreThink too, so a think that should have been skipped shows.
	if (s_pc_act_in == PC_IN_THINK || s_pc_act_in == PC_IN_PRETHINK)
		sv_player->v.nextthink = 0.001f;
	PC_Act(PC_IN_CMDSTART);
}

static void PC_PMMove(struct playermove_s *pm, qboolean)
{
	s_pc_seen[s_pc_ran].pm_x = pm->numphysent > 1 ? pm->physents[1].origin[0] : -9999.0f;
	pm->onground = -1;
	pm->numtouch = 0;
	if (s_pc_act_in == PC_IN_TOUCH)
	{
		Q_memset(pm->touchindex, 0, sizeof(pm->touchindex[0]) * 2);
		pm->touchindex[0].ent = 1;
		pm->touchindex[1].ent = 1;
		pm->numtouch = 2;
	}
	PC_Act(PC_IN_PMMOVE);
	if (s_pc_play_sounds)
		pm->PM_PlaySound(CHAN_STATIC, "!1", 1.0f, ATTN_NORM, 0, PITCH_NORM);
}

static void PC_CmdEnd(const edict_t *)
{
	if (s_pc_ran == s_pc_deactivate_shooter_at)
		host_client->active = FALSE;
	PC_Act(PC_IN_CMDEND);
	if (s_pc_ran == s_pc_move_target_at)
	{
		s_pc_edicts[1].v.origin[0] = 200.0f;
		SV_LinkEdict(&s_pc_edicts[1], FALSE);
	}
	s_pc_ran++;
}

static void PC_PreThink(edict_t *) { PC_Act(PC_IN_PRETHINK); }
static void PC_Think(edict_t *) { PC_Act(PC_IN_THINK); }
static void PC_PostThink(edict_t *) { PC_Act(PC_IN_POSTTHINK); }
static void PC_Touch(edict_t *, edict_t *) { PC_Act(PC_IN_TOUCH); }

// As the SDK's ClientDisconnect does: relinking a non-solid entity leaves it unlinked.
static void PC_ClientDisconnect(edict_t *e)
{
	e->v.solid = SOLID_NOT;
	SV_LinkEdict(e, FALSE);
}

static void PC_Field(delta_description_t *f, const char *name, int type, int offset, int size, int bits)
{
	Q_memset(f, 0, sizeof(*f));
	Q_strcpy(f->fieldName, name);
	f->fieldType = type;
	f->fieldOffset = offset;
	f->fieldSize = size;
	f->significant_bits = bits;
	f->premultiply = 1.0f;
	f->postmultiply = 1.0f;
}

class KtpPerCommandFixture : public KtpRewindFixture
{
public:
	KtpPerCommandFixture()
	{
		m_edicts = g_psv.edicts;
		m_world = g_psv.worldmodel;
		m_active = g_psv.active;
		m_paused = g_psv.paused;
		m_funcs = gEntityInterface;
		m_host_client = host_client;
		m_sv_player = sv_player;
		m_pmove = pmove;
		m_message = net_message;
		m_net_drop = net_drop;
		m_sv_delta = g_sv_delta;
		m_multicast = g_psv.multicast;

		m_limit = g_psvs.maxclientslimit;
		g_psvs.maxclientslimit = 3;
		Rehlds_Interfaces_InitClients();

		Q_memset(s_pc_edicts, 0, sizeof(s_pc_edicts));
		Q_memset(&m_model, 0, sizeof(m_model));
		for (int i = 0; i < 3; i++)
		{
			m_model.mins[i] = -4096.0f;
			m_model.maxs[i] = 4096.0f;
		}
		g_psv.edicts = s_pc_edicts;
		m_num_edicts = g_psv.num_edicts;
		g_psv.num_edicts = 3;
		m_max_edicts = g_psv.max_edicts;
		g_psv.max_edicts = 4;
		g_psv.worldmodel = &m_model;
		g_psv.active = TRUE;
		g_psv.paused = FALSE;
		m_time = g_psv.time;
		g_psv.time = 10.0;
		gEntityInterface.pfnSetAbsBox = &PC_SetAbsBox;
		gEntityInterface.pfnCmdStart = &PC_CmdStart;
		gEntityInterface.pfnCmdEnd = &PC_CmdEnd;
		gEntityInterface.pfnPM_Move = &PC_PMMove;
		gEntityInterface.pfnPlayerPreThink = &PC_PreThink;
		gEntityInterface.pfnThink = &PC_Think;
		gEntityInterface.pfnTouch = &PC_Touch;
		gEntityInterface.pfnPlayerPostThink = &PC_PostThink;
		gEntityInterface.pfnClientDisconnect = &PC_ClientDisconnect;
		SV_ClearWorld();
		s_pc_play_sounds = false;
		s_pc_physent_before_player = false;
		g_RehldsHookchains.m_SV_AllowPhysent.registerHook(&PC_AllowPhysent, HC_PRIORITY_DEFAULT);
		g_RehldsHookchains.m_SV_StartSound.registerHook(&PC_StartSound, HC_PRIORITY_DEFAULT);

		target = &s_rw_clients[0];
		target->active = TRUE;
		target->edict = &s_pc_edicts[1];
		target->edict->v.solid = SOLID_SLIDEBOX;
		target->edict->v.flags = FL_CLIENT;
		target->edict->v.health = 100.0f;
		target->edict->v.maxs[2] = 36.0f;
		target->edict->v.size[2] = 72.0f;
		target->edict->v.origin[1] = PC_TRUE_Y;
		SV_LinkEdict(target->edict, FALSE);

		cl->edict = &s_pc_edicts[2];
		cl->connected = TRUE;
		cl->movevars = sv_movevars;
		host_client = cl;
		sv_player = cl->edict;
		pmove = &g_svmove;

		for (int i = 0; i < SV_UPDATE_BACKUP; i++)
		{
			entity_state_t *e = &m_states[i];
			Q_memset(e, 0, sizeof(*e));
			client_frame_t *f = &cl->frames[SV_UPDATE_MASK & (cl->netchan.outgoing_sequence + ~i)];
			e->number = 1;
			e->health = 100;
			e->origin[0] = (float)(f->senttime - realtime) * PC_SPEED;
			e->origin[1] = PC_TRUE_Y;
			f->entities.num_entities = 1;
			f->entities.entities = e;
		}

		PC_Field(&m_fields[0], "lerp_msec", DT_SHORT, offsetof(usercmd_t, lerp_msec), 1, 9);
		PC_Field(&m_fields[1], "msec", DT_BYTE, offsetof(usercmd_t, msec), 1, 8);
		PC_Field(&m_fields[2], "buttons", DT_SHORT, offsetof(usercmd_t, buttons), 1, 16);
		Q_memset(&m_delta, 0, sizeof(m_delta));
		m_delta.fieldCount = 3;
		m_delta.pdd = m_fields;
		m_info.next = NULL;
		m_info.name = "usercmd_t";
		m_info.loadfile = "";
		m_info.delta = &m_delta;
		g_sv_delta = &m_info;
#ifdef REHLDS_OPT_PEDANTIC
		m_usercmd_delta = g_pusercmddelta;
		g_pusercmddelta = &m_delta;
#endif
#ifdef REHLDS_JIT
		g_DeltaJitRegistry.CreateAndRegisterDeltaJIT(&m_delta);
#endif
		s_pc_deactivate_shooter_at = -1;
		s_pc_move_target_at = -1;
		ActAt(PC_IN_NONE, -1, NULL);
	}

	void ActAt(pc_callback_t where, int command, void (*act)(void))
	{
		s_pc_act_in = where;
		s_pc_act_at = command;
		s_pc_act = act;
		s_pc_acted = 0;
	}

	// Everything the real SV_DropClient touches, and a second player to be rewound.
	void ReadyToDrop()
	{
		g_psvs.maxclients = 3;
		g_psv.num_edicts = 4;

		second = &s_rw_clients[2];
		second->active = TRUE;
		second->edict = &s_pc_edicts[3];
		second->edict->v = target->edict->v;
		second->edict->v.origin[1] = -PC_TRUE_Y;
		SV_LinkEdict(second->edict, FALSE);

		for (int i = 0; i < SV_UPDATE_BACKUP; i++)
		{
			client_frame_t *f = &cl->frames[SV_UPDATE_MASK & (cl->netchan.outgoing_sequence + ~i)];
			s_pc_pair[i][0] = f->entities.entities[0];
			s_pc_pair[i][1] = f->entities.entities[0];
			s_pc_pair[i][1].number = 3;
			s_pc_pair[i][1].origin[1] = -PC_TRUE_Y;
			f->entities.entities = s_pc_pair[i];
			f->entities.num_entities = 2;
		}

		for (int i = 0; i < 3; i++)
		{
			netchan_t *chan = &s_rw_clients[i].netchan;
			chan->message.data = chan->message_buf;
			chan->message.maxsize = sizeof(chan->message_buf);
			chan->message.flags = SIZEBUF_ALLOW_OVERFLOW;
			chan->remote_address.type = NA_LOOPBACK;
			chan->connect_time = realtime;
		}

		// One leaf for the whole map, which is what a sound looks its listeners up in.
		Q_memset(&m_leaf, 0, sizeof(m_leaf));
		m_leaf.contents = CONTENTS_EMPTY;
		m_model.leafs = &m_leaf;
		m_model.nodes = (mnode_t *)&m_leaf;
		g_psv.multicast.data = g_psv.multicast_buf;
		g_psv.multicast.maxsize = sizeof(g_psv.multicast_buf);
		g_psv.multicast.cursize = 0;
		s_pc_play_sounds = true;

		cl->spawned = TRUE;
		cl->edict->v.solid = SOLID_SLIDEBOX;
		cl->edict->v.flags = FL_CLIENT;
	}

	void CheckBothRestored(const char *what)
	{
		CheckRestored(what);
		DOUBLES_EQUAL(what, 0.0, second->edict->v.origin[0], 0.0);
		DOUBLES_EQUAL(what, -PC_TRUE_Y, second->edict->v.origin[1], 0.0);
		DOUBLES_EQUAL(what, -16.0, second->edict->v.absmin[0], 0.0);
	}

	~KtpPerCommandFixture()
	{
		g_RehldsHookchains.m_SV_StartSound.unregisterHook(&PC_StartSound);
		g_RehldsHookchains.m_SV_AllowPhysent.unregisterHook(&PC_AllowPhysent);
		g_psv.multicast = m_multicast;
#ifdef REHLDS_JIT
		g_DeltaJitRegistry.Cleanup();
#endif
		g_sv_delta = m_sv_delta;
#ifdef REHLDS_OPT_PEDANTIC
		g_pusercmddelta = m_usercmd_delta;
#endif
		net_drop = m_net_drop;
		net_message = m_message;
		pmove = m_pmove;
		sv_player = m_sv_player;
		host_client = m_host_client;
		gEntityInterface = m_funcs;
		g_psv.paused = m_paused;
		g_psv.time = m_time;
		g_psv.active = m_active;
		g_psv.worldmodel = m_world;
		g_psv.edicts = m_edicts;
		g_psv.num_edicts = m_num_edicts;
		g_psv.max_edicts = m_max_edicts;
		Rehlds_Interfaces_FreeClients();
		g_psvs.maxclientslimit = m_limit;
		Q_memset(truepositions, 0, sizeof(truepositions));
	}

	// cmds[0] is the newest, as in the engine. lost is what the netchan reports missing.
	void Packet(usercmd_t *cmds, int numcmds, int numbackup, int lost)
	{
		const int seq = cl->netchan.incoming_sequence;
		Q_memset(m_buf, 0, sizeof(m_buf));
		net_message.data = m_buf;
		net_message.maxsize = sizeof(m_buf);
		net_message.cursize = 0;
		net_message.flags = SIZEBUF_CHECK_OVERFLOW;

		MSG_WriteByte(&net_message, 0);
		MSG_WriteByte(&net_message, 0);
		MSG_WriteByte(&net_message, 0);
		MSG_WriteByte(&net_message, numbackup);
		MSG_WriteByte(&net_message, numcmds);
		usercmd_t null_cmd;
		Q_memset(&null_cmd, 0, sizeof(null_cmd));
		usercmd_t *from = &null_cmd;
		for (int i = numcmds + numbackup - 1; i >= 0; i--)
		{
			cmds[i].lerp_msec = 50;
			MSG_StartBitWriting(&net_message);
			DELTA_WriteDelta((byte *)from, (byte *)&cmds[i], TRUE, &m_delta, NULL);
			MSG_EndBitWriting(&net_message);
			from = &cmds[i];
		}

		const int len = net_message.cursize - 2;
		m_buf[0] = (byte)len;
		m_buf[1] = COM_BlockSequenceCRCByte(&m_buf[2], len, seq);
		COM_Munge(&m_buf[2], len, seq);

		s_pc_ran = 0;
		s_pc_started = 0;
		s_pc_after_drop = 0;
		s_pc_physents = 0;
		s_pc_sounds = 0;
		s_pc_sounds_not_from_player = 0;
		s_pc_links = 0;
		Q_memset(s_pc_seen, 0, sizeof(s_pc_seen));
		msg_readcount = 0;
		msg_badread = 0;
		g_balreadymoved = 0;
		// SV_ParseMove adds 1 - numcmds to the netchan's count of missing sequences.
		net_drop = lost + numcmds - 1;
		SV_ParseMove(cl);
		CHECK("control: the packet did not parse", !msg_badread);
	}

	void CheckRestored(const char *what)
	{
		DOUBLES_EQUAL(what, 0.0, target->edict->v.origin[0], 0.0);
		DOUBLES_EQUAL(what, PC_TRUE_Y, target->edict->v.origin[1], 0.0);
		DOUBLES_EQUAL(what, -16.0, target->edict->v.absmin[0], 0.0);
		CHECK(what, !g_ktp_rewind.open);
	}

	client_t *target;
	client_t *second;

private:
	edict_t *m_edicts;
	int m_num_edicts;
	int m_max_edicts;
	int m_limit;
	model_t *m_world;
	qboolean m_active;
	qboolean m_paused;
	double m_time;
	DLL_FUNCTIONS m_funcs;
	client_t *m_host_client;
	edict_t *m_sv_player;
	playermove_t *m_pmove;
	sizebuf_t m_message;
	int m_net_drop;
	delta_info_t *m_sv_delta;
	delta_t *m_usercmd_delta;
	sizebuf_t m_multicast;
	mleaf_t m_leaf;
	model_t m_model;
	entity_state_t m_states[MULTIPLAYER_BACKUP];
	delta_description_t m_fields[3];
	delta_t m_delta;
	delta_info_t m_info;
	byte m_buf[1024];
};

static void PC_Cmd(usercmd_t *cmd, int msec, int buttons)
{
	Q_memset(cmd, 0, sizeof(*cmd));
	cmd->msec = (byte)msec;
	cmd->buttons = (unsigned short)buttons;
}

static void PC_CheckSeen(const char *what, int i, double depth_ms)
{
	DOUBLES_EQUAL(what, depth_ms, s_pc_seen[i].depth_ms, 0.05);
	DOUBLES_EQUAL(what, depth_ms, s_pc_seen[i].sample_ms, 0.05);
	// Movement collides with the target where it really is, whatever the rewind.
	DOUBLES_EQUAL(what, 0.0, s_pc_seen[i].pm_x, 0.0);
}

// Off: one rewind and one restore per packet, every command at the packet's own depth.
TEST(PerCommandOffIsOneRewindPerPacket, KtpRewind, 5000)
{
	EngineInitializer engInitGuard;
	KtpPerCommandFixture f;
	unsigned int rng = 1;
	int batched = 0;

	for (int n = 0; n < 500; n++)
	{
		usercmd_t cmds[64];
		int numcmds = 1 + n % 6;
		int numbackup = n % 3;
		int lost = (n / 7) % 5;
		for (int i = 0; i < numcmds + numbackup; i++)
		{
			rng = rng * 1103515245u + 12345u;
			PC_Cmd(&cmds[i], (rng >> 16) % 40, (rng >> 24) & (IN_ATTACK | IN_FORWARD));
		}
		f.Packet(cmds, numcmds, numbackup, lost);

		LONGS_EQUAL("commands run", numcmds + lost, s_pc_ran);
		LONGS_EQUAL("one rewind, one restore", 2, s_pc_links);
		for (int i = 0; i < s_pc_ran; i++)
		{
			PC_CheckSeen("off depth", i, PC_BASE_MS);
			UINT32_EQUALS("off flags", KTP_REWIND_ATTEMPTED | KTP_REWIND_REACHED, s_pc_seen[i].flags);
		}
		f.CheckRestored("off restore");
		batched += numcmds > 1;
	}
	CHECK("control: no batched packet was sent", batched > 0);
}

TEST(PerCommandJudgesEachShotAtItsOwnTime, KtpRewind, 1000)
{
	EngineInitializer engInitGuard;
	KtpPerCommandFixture f;
	sv_unlag_percmd.value = 1.0f;
	usercmd_t cmds[8];

	// Uneven msec, so counting a command's own msec or skipping the newest shows.
	PC_Cmd(&cmds[0], 4, IN_ATTACK);
	PC_Cmd(&cmds[1], 7, IN_ATTACK);
	PC_Cmd(&cmds[2], 9, IN_ATTACK);
	f.Packet(cmds, 3, 0, 0);
	LONGS_EQUAL("commands run", 3, s_pc_ran);
	PC_CheckSeen("oldest", 0, PC_BASE_MS + 11.0);
	PC_CheckSeen("middle", 1, PC_BASE_MS + 4.0);
	PC_CheckSeen("newest is unshifted", 2, PC_BASE_MS);
	LONGS_EQUAL("one rewind per firing command", 6, s_pc_links);
	UINT32_EQUALS("flags", KTP_REWIND_ATTEMPTED | KTP_REWIND_REACHED | KTP_REWIND_PER_COMMAND, s_pc_seen[0].flags);
	f.CheckRestored("three shots");

	// One command per packet: nothing to correct, same work as off.
	f.Packet(cmds, 1, 0, 0);
	PC_CheckSeen("single", 0, PC_BASE_MS);
	LONGS_EQUAL("single links", 2, s_pc_links);

	// Nobody firing: the packet's own rewind and no more.
	for (int i = 0; i < 3; i++)
		cmds[i].buttons = IN_FORWARD | IN_JUMP;
	f.Packet(cmds, 3, 0, 0);
	for (int i = 0; i < 3; i++)
		PC_CheckSeen("not firing", i, PC_BASE_MS);
	LONGS_EQUAL("not firing links", 2, s_pc_links);

	// A shot in the middle: the commands around it keep the packet's rewind.
	cmds[1].buttons = IN_ATTACK2;
	f.Packet(cmds, 3, 0, 0);
	PC_CheckSeen("before the shot", 0, PC_BASE_MS);
	PC_CheckSeen("the shot", 1, PC_BASE_MS + 4.0);
	PC_CheckSeen("after the shot", 2, PC_BASE_MS);
	LONGS_EQUAL("middle shot links", 6, s_pc_links);
	f.CheckRestored("middle shot");

	// A command over 50 ms runs in two halves, both at its own time.
	PC_Cmd(&cmds[0], 6, 0);
	PC_Cmd(&cmds[1], 80, IN_ATTACK);
	f.Packet(cmds, 2, 0, 0);
	LONGS_EQUAL("split run", 3, s_pc_ran);
	PC_CheckSeen("first half", 0, PC_BASE_MS + 6.0);
	PC_CheckSeen("second half", 1, PC_BASE_MS + 6.0);
	PC_CheckSeen("after the split", 2, PC_BASE_MS);
	f.CheckRestored("split");
}

TEST(PerCommandCountsBackupsAndNotReplays, KtpRewind, 1000)
{
	EngineInitializer engInitGuard;
	KtpPerCommandFixture f;
	sv_unlag_percmd.value = 1.0f;
	usercmd_t cmds[8];

	PC_Cmd(&cmds[0], 5, IN_ATTACK);
	PC_Cmd(&cmds[1], 6, IN_ATTACK);
	PC_Cmd(&cmds[2], 7, IN_ATTACK);
	PC_Cmd(&cmds[3], 8, IN_ATTACK);

	// Two new, one of the two backups recovered.
	f.Packet(cmds, 2, 2, 1);
	LONGS_EQUAL("one backup run", 3, s_pc_ran);
	PC_CheckSeen("recovered backup", 0, PC_BASE_MS + 11.0);
	PC_CheckSeen("older new", 1, PC_BASE_MS + 5.0);
	PC_CheckSeen("newest", 2, PC_BASE_MS);
	f.CheckRestored("backup");

	// Four lost, two recoverable: the first two are replays of the previous packet's command.
	PC_Cmd(&f.cl->lastcmd, 9, IN_ATTACK);
	f.cl->lastcmd.lerp_msec = 50;
	f.Packet(cmds, 2, 2, 4);
	LONGS_EQUAL("replays and backups run", 6, s_pc_ran);
	PC_CheckSeen("replay 1", 0, PC_BASE_MS);
	PC_CheckSeen("replay 2", 1, PC_BASE_MS);
	PC_CheckSeen("oldest backup", 2, PC_BASE_MS + 18.0);
	PC_CheckSeen("newer backup", 3, PC_BASE_MS + 11.0);
	PC_CheckSeen("older new after replay", 4, PC_BASE_MS + 5.0);
	PC_CheckSeen("newest after replay", 5, PC_BASE_MS);
	f.CheckRestored("replay");

	// Past the engine's 24-drop gate nothing lost is run at all.
	f.Packet(cmds, 2, 2, 30);
	LONGS_EQUAL("only new commands run", 2, s_pc_ran);
	PC_CheckSeen("older new past the gate", 0, PC_BASE_MS + 5.0);
	f.CheckRestored("drop gate");
}

TEST(PerCommandComposesWithTheOtherCvars, KtpRewind, 1000)
{
	EngineInitializer engInitGuard;
	usercmd_t cmds[8];
	PC_Cmd(&cmds[0], 40, IN_ATTACK);
	PC_Cmd(&cmds[1], 40, IN_ATTACK);
	{
		// The shift is spent inside sv_maxunlag, so it cannot take a shot past it.
		KtpPerCommandFixture f;
		sv_unlag_percmd.value = 1.0f;
		f.cl->latency = 0.28f;
		f.Packet(cmds, 2, 0, 0);
		PC_CheckSeen("clamped shift", 0, 350.0);
		CHECK("clamped shift is not flagged", s_pc_seen[0].flags & KTP_REWIND_CLAMPED);
		PC_CheckSeen("newest under the ceiling", 1, 330.0);
		CHECK("newest was flagged clamped", !(s_pc_seen[1].flags & KTP_REWIND_CLAMPED));
		f.CheckRestored("clamp");
	}
	{
		KtpPerCommandFixture f;
		sv_unlag_percmd.value = 1.0f;
		sv_unlagpush.value = 0.02f;
		sv_unlag_estimator.value = 1.0f;
		f.Packet(cmds, 2, 0, 0);
		PC_CheckSeen("pushed", 0, PC_BASE_MS + 20.0);
		PC_CheckSeen("pushed newest", 1, PC_BASE_MS - 20.0);
		CHECK("estimator bit lost", s_pc_seen[0].flags & KTP_REWIND_ESTIMATOR);
		CHECK("per-command bit lost", s_pc_seen[0].flags & KTP_REWIND_PER_COMMAND);
	}
	{
		// A paused server zeroes msec and buttons, so there is nothing to shift by.
		KtpPerCommandFixture f;
		sv_unlag_percmd.value = 1.0f;
		g_psv.paused = TRUE;
		f.Packet(cmds, 2, 0, 0);
		PC_CheckSeen("paused", 0, PC_BASE_MS);
		LONGS_EQUAL("paused links", 2, s_pc_links);
		f.CheckRestored("paused");
	}
	{
		KtpPerCommandFixture f;
		sv_unlag_percmd.value = 1.0f;
		sv_unlag.value = 0.0f;
		f.Packet(cmds, 2, 0, 0);
		DOUBLES_EQUAL("sv_unlag 0 rewound", 0.0, s_pc_seen[0].depth_ms, 0.0);
		LONGS_EQUAL("sv_unlag 0 relinked", 0, s_pc_links);
		f.CheckRestored("sv_unlag 0");
	}
	{
		KtpPerCommandFixture f;
		sv_unlag_percmd.value = 1.0f;
		f.cl->fakeclient = TRUE;
		f.Packet(cmds, 2, 0, 0);
		LONGS_EQUAL("a bot was compensated", 0, s_pc_links);
	}
	{
		// Every frame is newer than the target time: nothing moves, and nothing is left open.
		KtpPerCommandFixture f;
		sv_unlag_percmd.value = 1.0f;
		for (int i = 0; i < SV_UPDATE_BACKUP; i++)
			f.cl->frames[i].senttime = realtime;
		f.Packet(cmds, 2, 0, 0);
		DOUBLES_EQUAL("history miss rewound", 0.0, s_pc_seen[0].depth_ms, 0.0);
		CHECK("history miss reached", !(s_pc_seen[0].flags & KTP_REWIND_REACHED));
		f.CheckRestored("history miss");
	}
}

TEST(PerCommandKeepsTheTruePositions, KtpRewind, 1000)
{
	EngineInitializer engInitGuard;
	usercmd_t cmds[8];
	for (int i = 0; i < 3; i++)
		PC_Cmd(&cmds[i], 5, IN_ATTACK);
	{
		// Teleported by the first shot: later rewinds must hand back the new place, not the old.
		KtpPerCommandFixture f;
		sv_unlag_percmd.value = 1.0f;
		s_pc_move_target_at = 0;
		f.Packet(cmds, 3, 0, 0);
		PC_CheckSeen("before the teleport", 0, PC_BASE_MS + 10.0);
		DOUBLES_EQUAL("movement saw the old place", 200.0, s_pc_seen[1].pm_x, 0.0);
		DOUBLES_EQUAL("teleport undone", 200.0, f.target->edict->v.origin[0], 0.0);
	}
	{
		// A shooter no longer active mid-packet: not rewound again, and the one rewind undone.
		KtpPerCommandFixture f;
		sv_unlag_percmd.value = 1.0f;
		s_pc_deactivate_shooter_at = 0;
		f.Packet(cmds, 3, 0, 0);
		LONGS_EQUAL("one rewind, one restore", 2, s_pc_links);
		f.CheckRestored("inactive shooter");
	}
}

static void PC_CheckDrop(pc_callback_t where, int command, int percmd, int lost)
{
	KtpPerCommandFixture f;
	f.ReadyToDrop();
	sv_unlag_percmd.value = (float)percmd;
	usercmd_t cmds[8];
	for (int i = 0; i < 4; i++)
		PC_Cmd(&cmds[i], 5, IN_ATTACK);
	f.ActAt(where, command, &PC_Drop);
	f.Packet(cmds, 3, 1, lost);

	LONGS_EQUAL("control: the client was not dropped", 1, s_pc_acted);
	CHECK("control: the drop left an edict", !f.cl->edict && !f.cl->connected);
	CHECK("control: nothing was rewound", s_pc_seen[0].depth_ms >= PC_BASE_MS - 1.0f);
	LONGS_EQUAL("commands started", command + 1, s_pc_started);
	LONGS_EQUAL("commands ended", command + 1, s_pc_ran);
	LONGS_EQUAL("callbacks for a dropped client", 0, s_pc_after_drop);
	CHECK("a dropped client's flags came back", !(s_pc_edicts[2].v.flags & FL_CLIENT));
	f.CheckBothRestored("drop");
}

TEST(DropInTheLastCommandRestoresTargets, KtpRewind, 1000)
{
	EngineInitializer engInitGuard;
	for (int percmd = 0; percmd <= 1; percmd++)
		PC_CheckDrop(PC_IN_CMDEND, 2, percmd, 0);
}

TEST(DropInAnEarlierCommandStopsThePacket, KtpRewind, 1000)
{
	EngineInitializer engInitGuard;
	for (int percmd = 0; percmd <= 1; percmd++)
	{
		PC_CheckDrop(PC_IN_CMDEND, 0, percmd, 0);
		PC_CheckDrop(PC_IN_CMDEND, 1, percmd, 0);
		// Two replays of the previous command and a recovered backup run first.
		for (int command = 0; command < 5; command++)
			PC_CheckDrop(PC_IN_CMDEND, command, percmd, 3);
	}
}

TEST(DropInsideACommandEndsIt, KtpRewind, 1000)
{
	EngineInitializer engInitGuard;
	for (int percmd = 0; percmd <= 1; percmd++)
	for (int where = PC_IN_CMDSTART; where < PC_IN_CMDEND; where++)
	for (int command = 0; command < 3; command++)
		PC_CheckDrop((pc_callback_t)where, command, percmd, 0);
}

// A hook on one movement sound drops the player and the game's move code plays another.
TEST(MovementSoundAfterADropStillNamesThePlayer, KtpRewind, 1000)
{
	EngineInitializer engInitGuard;
	usercmd_t cmds[8];
	for (int i = 0; i < 3; i++)
		PC_Cmd(&cmds[i], 5, IN_ATTACK);

	for (int drop = 0; drop <= 1; drop++)
	{
		KtpPerCommandFixture f;
		f.ReadyToDrop();
		if (drop)
			f.ActAt(PC_IN_PMMOVE, 1, &PC_Drop);
		f.Packet(cmds, 3, 0, 0);
		LONGS_EQUAL("control: the client was not dropped", drop, s_pc_acted);
		LONGS_EQUAL("one sound per move", drop ? 2 : 3, s_pc_sounds);
		LONGS_EQUAL("a sound from something else", 0, s_pc_sounds_not_from_player);
		CHECK("the other players did not get it", s_pc_sound_bytes[0] > 0 && s_pc_sound_bytes[2] > 0);
		LONGS_EQUAL("the player got their own sound", 0, s_pc_sound_bytes[1]);
		f.CheckBothRestored("sound");
	}
}

// Dropped while the move's collision list is built: the game's move code never runs.
TEST(DropWhileListingPhysentsSkipsTheMove, KtpRewind, 1000)
{
	EngineInitializer engInitGuard;
	KtpPerCommandFixture f;
	f.ReadyToDrop();
	usercmd_t cmd;
	PC_Cmd(&cmd, 5, IN_ATTACK);
	f.ActAt(PC_IN_PHYSENT, 0, &PC_Drop);
	f.Packet(&cmd, 1, 0, 0);
	LONGS_EQUAL("control: the client was not dropped", 1, s_pc_acted);
	LONGS_EQUAL("the move ran", 0, s_pc_sounds);
	LONGS_EQUAL("the command was ended", 1, s_pc_ran);
	f.CheckBothRestored("physent drop");
}

// The other players stand in different area nodes, so the walk still has a node to visit.
TEST(DropInOneAreaNodeSkipsTheRest, KtpRewind, 1000)
{
	EngineInitializer engInitGuard;
	usercmd_t cmd;
	PC_Cmd(&cmd, 5, IN_ATTACK);
	for (int drop = 0; drop <= 1; drop++)
	{
		KtpPerCommandFixture f;
		f.ReadyToDrop();
		if (drop)
			f.ActAt(PC_IN_PHYSENT, 0, &PC_Drop);
		f.Packet(&cmd, 1, 0, 0);
		LONGS_EQUAL("control: the client was not dropped", drop, s_pc_acted);
		LONGS_EQUAL("entities offered to the hook", drop ? 1 : 2, s_pc_physents);
		LONGS_EQUAL("callbacks for a dropped client", 0, s_pc_after_drop);
	}
}

// The walk has already saved the player as the next entity when the hook drops them.
TEST(DropOfTheNextPhysentStopsTheWalk, KtpRewind, 1000)
{
	EngineInitializer engInitGuard;
	KtpPerCommandFixture f;
	f.ReadyToDrop();
	// No rewind, which would relink the others behind the player.
	sv_unlag.value = 0.0f;
	f.cl->edict->v.origin[1] = -PC_TRUE_Y;
	SV_LinkEdict(f.cl->edict, FALSE);
	usercmd_t cmd;
	PC_Cmd(&cmd, 5, IN_ATTACK);
	s_pc_physent_before_player = true;
	f.ActAt(PC_IN_PHYSENT, 0, &PC_Drop);
	f.Packet(&cmd, 1, 0, 0);
	LONGS_EQUAL("control: the client was not dropped", 1, s_pc_acted);
	CHECK("control: the player is still linked", !s_pc_edicts[2].area.next);
	LONGS_EQUAL("the move ran", 0, s_pc_sounds);
	LONGS_EQUAL("the command was ended", 1, s_pc_ran);
}

TEST(DropInHalfOfASplitCommand, KtpRewind, 1000)
{
	EngineInitializer engInitGuard;
	for (int half = 0; half < 2; half++)
	{
		KtpPerCommandFixture f;
		f.ReadyToDrop();
		usercmd_t cmd;
		PC_Cmd(&cmd, 80, IN_ATTACK);
		f.ActAt(PC_IN_POSTTHINK, half, &PC_Drop);
		f.Packet(&cmd, 1, 0, 0);
		LONGS_EQUAL("halves started", half + 1, s_pc_started);
		LONGS_EQUAL("halves ended", half + 1, s_pc_ran);
		f.CheckBothRestored("split drop");
	}
}

TEST(CompensationTurnedOffMidPacketStillRestores, KtpRewind, 1000)
{
	EngineInitializer engInitGuard;
	static void (*const changes[])(void) = { &PC_LwOff, &PC_LcOff, &PC_Deactivate, &PC_UnlagOff, &PC_Disallow };
	usercmd_t cmds[8];
	for (int i = 0; i < 3; i++)
		PC_Cmd(&cmds[i], 5, IN_ATTACK);

	for (int percmd = 0; percmd <= 1; percmd++)
	for (size_t c = 0; c < sizeof(changes) / sizeof(changes[0]); c++)
	for (int command = 0; command < 3; command++)
	{
		KtpPerCommandFixture f;
		f.ReadyToDrop();
		sv_unlag_percmd.value = (float)percmd;
		f.ActAt(PC_IN_POSTTHINK, command, changes[c]);
		f.Packet(cmds, 3, 0, 0);
		LONGS_EQUAL("control: nothing changed", 1, s_pc_acted);
		LONGS_EQUAL("commands run", 3, s_pc_ran);
		f.CheckBothRestored("turned off");
	}
}

// The restore must belong to this packet's setup: a drop clears fakeclient, which is what
// said there was no setup.
TEST(DroppedFakeClientLeavesTargetsAlone, KtpRewind, 1000)
{
	EngineInitializer engInitGuard;
	KtpPerCommandFixture f;
	f.ReadyToDrop();
	usercmd_t cmd;
	PC_Cmd(&cmd, 5, IN_ATTACK);
	f.Packet(&cmd, 1, 0, 0);
	f.CheckBothRestored("first packet");
	CHECK("control: no old record left", truepositions[0].needrelink);

	const float x = truepositions[0].initial_correction_org[0];
	f.target->edict->v.origin[0] = x;
	SV_LinkEdict(f.target->edict, FALSE);
	f.cl->fakeclient = TRUE;
	f.ActAt(PC_IN_CMDEND, 0, &PC_Drop);
	f.Packet(&cmd, 1, 0, 0);
	LONGS_EQUAL("control: the client was not dropped", 1, s_pc_acted);
	DOUBLES_EQUAL("moved by an old packet's record", x, f.target->edict->v.origin[0], 0.0);
}

TEST(PerCommandCountsPacketSamplesOnce, KtpRewind, 1000)
{
	KtpRewindFixture f;
	bool profiling = g_ktp_profiling_enabled;
	uint32 attempts = g_ktp_rewind_attempts;
	uint32 floored = g_ktp_net_interp_floor_hits;
	g_ktp_profiling_enabled = true;
	f.cl->lastcmd.lerp_msec = 5;

	f.Setup();
	SV_RestoreMove(f.cl);
	SV_SetupMove(f.cl, 10, false);
	SV_RestoreMove(f.cl);
	g_ktp_profiling_enabled = profiling;

	UINT32_EQUALS("rewinds are counted each time", 2u, g_ktp_rewind_attempts - attempts);
	UINT32_EQUALS("the packet's interp once", 1u, g_ktp_net_interp_floor_hits - floored);
}
