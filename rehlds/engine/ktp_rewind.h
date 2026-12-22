/*
*	KTP: the rewind record behind the ktp_rewind_v1 plugin API.
*	Declared here so the tests hold the same functions the engine calls.
*/

#pragma once

#include "ktp_rewind_api.h"
#include "ktp_rewind_shift_api.h"
#include "ktp_rewind_frame_api.h"

// sample.flags bit 7: sv_unlag_percmd on for this packet. Defined here and not in
// ktp_rewind_api.h because CI holds that header byte-identical to KTPAMXX's copy.
#define KTP_REWIND_PER_COMMAND      (1u << 7)

typedef struct ktp_rewind_record_s
{
	int slot;            // owner client slot, -1 when none
	int sequence;        // owner's netchan.incoming_sequence at SV_SetupMove
	qboolean open;
	ktp_rewind_sample_t sample;
	float frame_gap_us;  // realtime - oldrealtime of the frame running this packet
} ktp_rewind_record_t;

extern ktp_rewind_record_t g_ktp_rewind;
extern ktp_rewind_api_v1_t g_ktp_rewind_api_v1;
extern ktp_rewind_shift_api_v1_t g_ktp_rewind_shift_api_v1;
extern ktp_rewind_frame_api_v1_t g_ktp_rewind_frame_api_v1;

bool EXT_FUNC KTP_RewindGetCurrent(int slot, ktp_rewind_sample_t *out);
bool EXT_FUNC KTP_RewindGetTargetShift(int shooter, int target, float *units);
bool EXT_FUNC KTP_RewindGetFrameGap(int slot, float *gap_us);
void KTP_RewindRegisterApi(void);

// sv_unlag_percmd. Milliseconds cmds[index] was generated before cmds[0], the packet's newest
// command; 0 for a command holding neither attack button, which keeps the packet's rewind.
int KTP_RewindCmdAge(const usercmd_t *cmds, int index);
// Index of the first command SV_ParseMove runs, or -1 when that is a lastcmd replay or nothing.
int KTP_RewindFirstCmd(int numcmds, int numbackup, int drop);
// Moves the open rewind to age_ms. Restores first, so the true positions are never lost.
void KTP_RewindToAge(client_t *cl, int age_ms, int *current_ms);

// rehlds_api_impl.cpp; the plugin-API registry has no header of its own.
void EXT_FUNC Rehlds_RegisterPluginApi(const char *name, void *impl);
