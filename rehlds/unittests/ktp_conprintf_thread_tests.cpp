#include "precompiled.h"
#include "rehlds_tests_shared.h"
#include "cppunitlite/TestHarness.h"

#ifndef _WIN32
#include <pthread.h>

void KTP_MarkGameThread(void);

static int s_ktp_conprintf_hook_calls;

static void ktp_count_conprintf_hook(IRehldsHook_Con_Printf *chain, const char *text)
{
	s_ktp_conprintf_hook_calls++;
	chain->callNext(text);
}

static void *ktp_print_off_thread(void *)
{
	Con_Printf("ktp conprintf test: off the game thread\n");
	return NULL;
}

TEST(ConPrintfHooksRunOnlyOnTheGameThread, KtpConPrintf, 1000)
{
	KTP_MarkGameThread();
	s_ktp_conprintf_hook_calls = 0;
	g_RehldsHookchains.m_Con_Printf.registerHook(ktp_count_conprintf_hook, HC_PRIORITY_DEFAULT);

	Con_Printf("ktp conprintf test: on the game thread\n");
	LONGS_EQUAL("hooked on the game thread", 1, s_ktp_conprintf_hook_calls);

	pthread_t t;
	LONGS_EQUAL("thread started", 0, pthread_create(&t, NULL, ktp_print_off_thread, NULL));
	pthread_join(t, NULL);
	LONGS_EQUAL("not hooked off the game thread", 1, s_ktp_conprintf_hook_calls);

	g_RehldsHookchains.m_Con_Printf.unregisterHook(ktp_count_conprintf_hook);
}
#endif
