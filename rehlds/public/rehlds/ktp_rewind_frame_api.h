/*
*	KTP: how late the server frame running the open rewind's packet was, as a
*	named plugin API. Fetch it with
*	RehldsFuncs_t::GetPluginApi(KTP_REWIND_FRAME_API_V1).
*
*	The gap is realtime - oldrealtime of that frame: the time since the frame
*	before it started. On the 1500 fps grid a clean frame reads about 667 us; a
*	late one is the stall the shot's command waited out before it was run.
*
*	Its own header and name, not a widened ktp_rewind_v1: that layout is frozen.
*	The name is the version, the same rule. An engine that does not register the
*	name returns NULL, and a consumer reads that as "no frame gap".
*
*	Byte-mirrored into KTPAMXX public/resdk/engine/; CI diffs the two.
*/

#pragma once

#define KTP_REWIND_FRAME_API_V1 "ktp_rewind_frame_v1"

typedef struct ktp_rewind_frame_api_v1_s
{
	unsigned int size; // sizeof(ktp_rewind_frame_api_v1_t) as the engine was built
	// False unless the rewind record is open and belongs to client slot `slot`
	// (0-based, entity index - 1). Otherwise *gap_us is the frame gap in
	// microseconds, unclamped; the engine's own 0.25 s frametime cap does not apply.
	bool (*GetFrameGap)(int slot, float *gap_us);
} ktp_rewind_frame_api_v1_t;
