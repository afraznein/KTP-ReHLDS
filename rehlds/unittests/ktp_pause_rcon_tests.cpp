#include "precompiled.h"
#include "rehlds_tests_shared.h"
#include "cppunitlite/TestHarness.h"

extern cvar_t ktp_silent_pause;
extern double g_ktp_rcon_audit_last;
extern uint32 g_ktp_rcon_audits_suppressed;

// SV_BroadcastPauseState writes to every connected client; with none it only latches state.
struct ktp_pause_fixture_t
{
	int maxclients;
	qboolean paused;
	int temp;
	float silent;

	ktp_pause_fixture_t()
	{
		maxclients = g_psvs.maxclients;
		paused = g_psv.paused;
		temp = g_ktp_temporary_unpause;
		silent = ktp_silent_pause.value;
		g_psvs.maxclients = 0;
	}

	~ktp_pause_fixture_t()
	{
		SV_BroadcastPauseState(FALSE);
		g_psvs.maxclients = maxclients;
		g_psv.paused = paused;
		g_ktp_temporary_unpause = temp;
		ktp_silent_pause.value = silent;
	}
};

TEST(IsPausedHoldsThroughThePausedFrame, KtpPause, 1000)
{
	ktp_pause_fixture_t fx;

	g_psv.paused = TRUE;
	g_ktp_temporary_unpause = 0;
	CHECK("paused between frames", g_RehldsServerData.IsPaused());

	g_psv.paused = FALSE;
	g_ktp_temporary_unpause = 1;
	CHECK("paused inside the paused frame", g_RehldsServerData.IsPaused());

	g_ktp_temporary_unpause = 0;
	CHECK("not paused", !g_RehldsServerData.IsPaused());
}

TEST(SetPausedOutlivesThePausedFrame, KtpPause, 1000)
{
	ktp_pause_fixture_t fx;

	g_psv.paused = FALSE;
	g_ktp_temporary_unpause = 1;
	g_RehldsServerData.SetPaused(false);
	LONGS_EQUAL("frame end will not restore the pause", 0, g_ktp_temporary_unpause);
	CHECK("unpaused", !g_RehldsServerData.IsPaused());

	g_ktp_temporary_unpause = 1;
	g_RehldsServerData.SetPaused(true);
	LONGS_EQUAL("pause set explicitly", 0, g_ktp_temporary_unpause);
	CHECK("paused", g_RehldsServerData.IsPaused());
}

TEST(SpawnGetsTheNoticeOfALoudPause, KtpPause, 1000)
{
	ktp_pause_fixture_t fx;

	ktp_silent_pause.value = 0.0f;
	g_psv.paused = TRUE;
	g_ktp_temporary_unpause = 0;
	SV_BroadcastPauseState(TRUE);
	CHECK("loud pause", SV_KtpSpawnNeedsPauseNotice());

	g_psv.paused = FALSE;
	g_ktp_temporary_unpause = 1;
	CHECK("loud pause, inside the paused frame", SV_KtpSpawnNeedsPauseNotice());

	// The episode latched loud; a mid-episode flip does not change what clients were told.
	ktp_silent_pause.value = 1.0f;
	CHECK("cvar flipped mid-episode", SV_KtpSpawnNeedsPauseNotice());

	ktp_silent_pause.value = 0.0f;
	g_ktp_temporary_unpause = 0;
	SV_BroadcastPauseState(FALSE);
	CHECK("unpaused", !SV_KtpSpawnNeedsPauseNotice());
}

TEST(SpawnGetsNothingInASilentPause, KtpPause, 1000)
{
	ktp_pause_fixture_t fx;

	ktp_silent_pause.value = 1.0f;
	g_psv.paused = TRUE;
	g_ktp_temporary_unpause = 0;
	SV_BroadcastPauseState(TRUE);
	CHECK("silent pause", !SV_KtpSpawnNeedsPauseNotice());

	g_psv.paused = FALSE;
	g_ktp_temporary_unpause = 1;
	CHECK("silent pause, inside the paused frame", !SV_KtpSpawnNeedsPauseNotice());
}

TEST(SpawnGetsNothingWhenNotPaused, KtpPause, 1000)
{
	ktp_pause_fixture_t fx;

	ktp_silent_pause.value = 0.0f;
	g_psv.paused = TRUE;
	SV_BroadcastPauseState(TRUE);
	// Paused state cleared by something that sends no notice, such as a map change.
	g_psv.paused = FALSE;
	g_ktp_temporary_unpause = 0;
	CHECK("not paused", !SV_KtpSpawnNeedsPauseNotice());
}

static void ktp_rcon_adr(netadr_t *adr, unsigned char last)
{
	Q_memset(adr, 0, sizeof(*adr));
	adr->type = NA_IP;
	adr->ip[0] = 192;
	adr->ip[1] = 0;
	adr->ip[2] = 2;
	adr->ip[3] = last;
	adr->port = 27015;
}

TEST(SuppressedAuditsAreCountedOntoTheNext, KtpRconAudit, 1000)
{
	double savedRealtime = realtime;
	netadr_t a, b;
	ktp_rcon_adr(&a, 1);
	ktp_rcon_adr(&b, 2);
	uint32 suppressed = 99;

	SV_ResetRcon_f();
	g_ktp_rcon_audit_last = 0.0;
	g_ktp_rcon_audits_suppressed = 0;

	realtime = 100.0;
	CHECK("first failure audited", SV_RconFailureAuditAllowed(&a, &suppressed));
	LONGS_EQUAL("nothing suppressed before it", 0, suppressed);

	realtime = 100.2;
	CHECK("throttled", !SV_RconFailureAuditAllowed(&a, &suppressed));
	LONGS_EQUAL("a refusal reports nothing", 0, suppressed);
	realtime = 100.4;
	CHECK("throttled", !SV_RconFailureAuditAllowed(&b, &suppressed));
	realtime = 100.9;
	CHECK("throttled", !SV_RconFailureAuditAllowed(&a, &suppressed));

	realtime = 101.1;
	CHECK("next second audited", SV_RconFailureAuditAllowed(&b, &suppressed));
	LONGS_EQUAL("both sources' refusals counted", 3, suppressed);

	realtime = 102.5;
	CHECK("audited", SV_RconFailureAuditAllowed(&a, &suppressed));
	LONGS_EQUAL("count reset after it was reported", 0, suppressed);

	realtime = savedRealtime;
	g_ktp_rcon_audit_last = 0.0;
	g_ktp_rcon_audits_suppressed = 0;
}
