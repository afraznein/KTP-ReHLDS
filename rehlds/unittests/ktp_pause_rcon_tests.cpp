#include "precompiled.h"
#include "rehlds_tests_shared.h"
#include "cppunitlite/TestHarness.h"

extern cvar_t ktp_silent_pause;
extern double g_ktp_rcon_audit_last;
extern uint32 g_ktp_rcon_audits_suppressed;
extern double g_ktp_rcon_audit_flush_last;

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

TEST(ARepeatedPauseDoesNotRelatchTheEpisode, KtpPause, 1000)
{
	ktp_pause_fixture_t fx;

	ktp_silent_pause.value = 0.0f;
	g_psv.paused = TRUE;
	g_ktp_temporary_unpause = 0;
	SV_BroadcastPauseState(TRUE);
	CHECK("loud pause", SV_KtpSpawnNeedsPauseNotice());

	// A second pause call after the cvar flipped is still the same, loud, episode.
	ktp_silent_pause.value = 1.0f;
	SV_BroadcastPauseState(TRUE);
	CHECK("still loud after a repeated pause call", SV_KtpSpawnNeedsPauseNotice());

	SV_BroadcastPauseState(FALSE);
	g_psv.paused = FALSE;

	// The next episode latches the cvar afresh.
	g_psv.paused = TRUE;
	SV_BroadcastPauseState(TRUE);
	CHECK("new episode is silent", !SV_KtpSpawnNeedsPauseNotice());
}

TEST(APauseThatEndsWithoutABroadcastLeavesNoNotice, KtpPause, 1000)
{
	ktp_pause_fixture_t fx;

	ktp_silent_pause.value = 0.0f;
	g_psv.paused = TRUE;
	g_ktp_temporary_unpause = 0;
	SV_BroadcastPauseState(TRUE);
	CHECK("loud pause", SV_KtpSpawnNeedsPauseNotice());

	// Cleared and set again with no broadcast, as a map change and SetPaused do.
	g_RehldsServerData.SetPaused(false);
	g_RehldsServerData.SetPaused(true);
	CHECK("paused", g_RehldsServerData.IsPaused());
	CHECK("no client was told about this pause", !SV_KtpSpawnNeedsPauseNotice());

	g_RehldsServerData.SetPaused(false);
	SV_KtpPauseEpisodeReset();
	g_psv.paused = TRUE;
	SV_BroadcastPauseState(TRUE);
	CHECK("a pause after the reset is a new, announced episode", SV_KtpSpawnNeedsPauseNotice());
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

// SV_AddFailedRcon reads these; the unit-test build never registers them.
struct ktp_rcon_cvar_fixture_t
{
	float minf, maxf, mintime;
	double rt;

	ktp_rcon_cvar_fixture_t()
	{
		minf = sv_rcon_minfailures.value;
		maxf = sv_rcon_maxfailures.value;
		mintime = sv_rcon_minfailuretime.value;
		rt = realtime;
		sv_rcon_minfailures.value = 5.0f;
		sv_rcon_maxfailures.value = 10.0f;
		sv_rcon_minfailuretime.value = 30.0f;
		SV_ResetRcon_f();
		g_ktp_rcon_audit_last = 0.0;
		g_ktp_rcon_audits_suppressed = 0;
		g_ktp_rcon_audit_flush_last = 0.0;
	}

	~ktp_rcon_cvar_fixture_t()
	{
		sv_rcon_minfailures.value = minf;
		sv_rcon_maxfailures.value = maxf;
		sv_rcon_minfailuretime.value = mintime;
		realtime = rt;
		SV_ResetRcon_f();
		g_ktp_rcon_audit_last = 0.0;
		g_ktp_rcon_audits_suppressed = 0;
		g_ktp_rcon_audit_flush_last = 0.0;
	}
};

TEST(ASlowSteadySourceIsStillAudited, KtpRconAudit, 1000)
{
	ktp_rcon_cvar_fixture_t fx;
	netadr_t a;
	ktp_rcon_adr(&a, 7);
	uint32 suppressed = 0;
	int audited = 0, auditedLastMinute = 0;
	uint32 carried = 0;

	// One failure every 10 s for ten minutes: below the ban rate, so never banned.
	for (int k = 0; k < 60; k++)
	{
		realtime = 1000.0 + 10.0 * k;
		SV_AddFailedRcon(&a);
		CHECK("never banned", !SV_CheckRconFailure(&a));
		if (SV_RconFailureAuditAllowed(&a, &suppressed))
		{
			audited++;
			carried += suppressed;
			if (k >= 54)
				auditedLastMinute++;
		}
	}

	LONGS_EQUAL("three audits per minute", 30, audited);
	CHECK("still audited in the tenth minute", auditedLastMinute > 0);
	LONGS_EQUAL("every refusal carried onto a later audit or still pending", 30,
		carried + g_ktp_rcon_audits_suppressed);
}

TEST(ASuppressedCountIsFlushedWithoutALaterAudit, KtpRconAudit, 1000)
{
	ktp_rcon_cvar_fixture_t fx;
	netadr_t a, b;
	ktp_rcon_adr(&a, 9);
	ktp_rcon_adr(&b, 10);
	uint32 suppressed = 0;

	realtime = 500.0;
	CHECK("audited", SV_RconFailureAuditAllowed(&a, &suppressed));
	realtime = 500.5;
	CHECK("throttled", !SV_RconFailureAuditAllowed(&a, &suppressed));
	LONGS_EQUAL("one pending", 1, g_ktp_rcon_audits_suppressed);

	realtime = 530.0;
	SV_KtpFlushSuppressedRconAudits();
	LONGS_EQUAL("held while an audit is recent", 1, g_ktp_rcon_audits_suppressed);

	realtime = 561.0;
	SV_KtpFlushSuppressedRconAudits();
	LONGS_EQUAL("flushed a minute after the last audit", 0, g_ktp_rcon_audits_suppressed);

	// A banned source is refused without an audit, so only the flush reports it.
	realtime = 562.0;
	for (int k = 0; k < 5; k++)
		SV_AddFailedRcon(&b);
	CHECK("banned", SV_CheckRconFailure(&b));
	CHECK("refused", !SV_RconFailureAuditAllowed(&b, &suppressed));
	LONGS_EQUAL("one pending", 1, g_ktp_rcon_audits_suppressed);

	realtime = 600.0;
	SV_KtpFlushSuppressedRconAudits();
	LONGS_EQUAL("at most one flush a minute", 1, g_ktp_rcon_audits_suppressed);
	realtime = 621.5;
	SV_KtpFlushSuppressedRconAudits();
	LONGS_EQUAL("flushed again", 0, g_ktp_rcon_audits_suppressed);

	realtime = 622.0;
	CHECK("audited", SV_RconFailureAuditAllowed(&a, &suppressed));
	LONGS_EQUAL("a flushed count is not reported twice", 0, suppressed);
}
