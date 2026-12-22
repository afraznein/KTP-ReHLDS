/*
*
*    This program is free software; you can redistribute it and/or modify it
*    under the terms of the GNU General Public License as published by the
*    Free Software Foundation; either version 2 of the License, or (at
*    your option) any later version.
*
*    This program is distributed in the hope that it will be useful, but
*    WITHOUT ANY WARRANTY; without even the implied warranty of
*    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
*    General Public License for more details.
*
*    You should have received a copy of the GNU General Public License
*    along with this program; if not, write to the Free Software Foundation,
*    Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
*
*    In addition, as a special exception, the author gives permission to
*    link the code of this program with the Half-Life Game Engine ("HL
*    Engine") and Modified Game Libraries ("MODs") developed by Valve,
*    L.L.C ("Valve").  You must obey the GNU General Public License in all
*    respects for all of the code used other than the HL Engine and MODs
*    from Valve.  If you modify this file, you may extend this exception
*    to your version of the file, but you are not obligated to do so.  If
*    you do not wish to do so, delete this exception statement from your
*    version.
*
*/

#include "precompiled.h"
#include "ktp_nettelemetry.h"
#include "ktp_pushtelemetry.h"
#include "ktp_headnodevis.h"
#include <atomic>  // KTP: async log-writer telemetry counters

#ifndef _WIN32
#include <sys/resource.h>  // KTP: per-frame page-fault counters for spike attribution
#endif


typedef struct full_packet_entities_s
{
	int num_entities;
	entity_state_t entities[MAX_PACKET_ENTITIES];
} full_packet_entities_t;

int sv_lastnum;

extra_baselines_t g_sv_instance_baselines;

delta_t *g_pplayerdelta;
delta_t *g_pentitydelta;
delta_t *g_pcustomentitydelta;
delta_t *g_pclientdelta;
delta_t *g_pweapondelta;
#ifdef REHLDS_OPT_PEDANTIC
delta_t *g_pusercmddelta;
#endif

int hashstrings_collisions;

char *pr_strings;
qboolean scr_skipupdate;
float scr_centertime_off;
float g_LastScreenUpdateTime;

globalvars_t gGlobalVariables;
server_static_t g_psvs;
server_t g_psv;

// KTP Modification: Flag to track temporary unpause for chat (not static, used in rehlds_api_impl.cpp)
int g_ktp_temporary_unpause = 0;


// KTP: defined with the other profiler peak globals. Written once per frame at the top of
// SV_Frame_Internal and read by sub-functions (SV_WriteSpawn, SV_ReadPackets, etc.) to avoid
// redundant `ktp_profile_frame.value` cvar struct dereferences in hot paths.
extern bool g_ktp_profiling_enabled;
// KTP: net-health choke peak (defined with the other net accumulators below;
// forward-declared because the choke site precedes them)
extern int g_ktp_net_choke_peak;

// KTP: Flag to track if current command is from RCON (vs local console/LinuxGSM)
// Used to block quit/restart via RCON while allowing local console
int g_bRconCommand = 0;

// KTP: Internal function for SV_Rcon hook (just notification, no processing needed)
void SV_Rcon_hook_internal(const char *command, const char *from_ip, bool is_valid)
{
	// No-op: This hook is purely for notification/logging purposes
}

// KTP: routes ClientUserInfoChanged through the hookchain so extension-mode
// KTPAMXX can fire client_infochanged and refresh CPlayer::name. Off (0) restores
// the byte-exact pre-.929 path: the engine calls the game DLL directly and the
// chain never runs. Kill switch for the LAN — `ktp_userinfo_hook 0` in console
// needs no binary swap. Same shape as ktp_log_async's rollback.
cvar_t ktp_userinfo_hook = { "ktp_userinfo_hook", "1", 0, 0.0f, NULL };

// KTP: Internal implementation for SV_ClientUserInfoChanged hook.
// This IS the chain's terminal (m_OriginalFunc) — callChain invokes it when no
// hooks are registered — so it, and not the caller, owns the single dispatch to
// the game DLL. See the call-site comment in SV_ExtractFromUserinfo.
void SV_ClientUserInfoChanged_internal(IGameClient *pClient)
{
	client_t *cl = pClient->GetClient();
	gEntityInterface.pfnClientUserInfoChanged(cl->edict, cl->userinfo);
}

// KTP: Wrapper to call ClientUserInfoChanged through the hook chain
void SV_CallClientUserInfoChanged(client_t *cl)
{
	IGameClient *pClient = GetRehldsApiClient(cl);
	g_RehldsHookchains.m_SV_ClientUserInfoChanged.callChain(SV_ClientUserInfoChanged_internal, pClient);
}

rehlds_server_t g_rehlds_sv;

decalname_t sv_decalnames[MAX_BASE_DECALS];
int sv_decalnamecount;

UserMsg *sv_gpNewUserMsgs;
UserMsg *sv_gpUserMsgs;

playermove_t g_svmove;

qboolean g_bOutOfDateRestart;


delta_info_t *g_sv_delta;
delta_t *g_peventdelta;

//int num_servers;

int gPacketSuppressed;

char localinfo[MAX_LOCALINFO];
char localmodels[MAX_MODELS][5];

ipfilter_t ipfilters[MAX_IPFILTERS];
int numipfilters;
userfilter_t userfilters[MAX_USERFILTERS];
int numuserfilters;


//cvar_t sv_language;

//cvar_t laddermode;

int sv_playermodel;

//int player_datacounts[32];
char outputbuf[MAX_ROUTEABLE_PACKET];

redirect_t sv_redirected;
netadr_t sv_redirectto;

GameType_e g_eGameType = GT_Unitialized;

char *gNullString = "";
int SV_UPDATE_BACKUP = SINGLEPLAYER_BACKUP;
int SV_UPDATE_MASK = (SINGLEPLAYER_BACKUP - 1);
// With `REHLDS_FIXES` enabled we can simply use `svc_startofusermessages` instead of the hard-coded constant
#ifdef REHLDS_FIXES
int giNextUserMsg = svc_startofusermessages;
#else // REHLDS_FIXES
int giNextUserMsg = 64;
#endif // REHLDS_FIXES

cvar_t sv_lan = { "sv_lan", "0", 0, 0.0f, NULL };
cvar_t sv_lan_rate = { "sv_lan_rate", "20000.0", 0, 0.0f, NULL };
cvar_t sv_aim = { "sv_aim", "1", FCVAR_SERVER | FCVAR_ARCHIVE , 0.0f, NULL };
cvar_t sv_allow_autoaim = { "sv_allow_autoaim", "1", FCVAR_SERVER | FCVAR_ARCHIVE, 0.0f, NULL };

cvar_t sv_skycolor_r = { "sv_skycolor_r", "0", 0, 0.0f, NULL };
cvar_t sv_skycolor_g = { "sv_skycolor_g", "0", 0, 0.0f, NULL };
cvar_t sv_skycolor_b = { "sv_skycolor_b", "0", 0, 0.0f, NULL };
cvar_t sv_skyvec_x = { "sv_skyvec_x", "0", 0, 0.0f, NULL };
cvar_t sv_skyvec_y = { "sv_skyvec_y", "0", 0, 0.0f, NULL };
cvar_t sv_skyvec_z = { "sv_skyvec_z", "0", 0, 0.0f, NULL };

cvar_t sv_spectatormaxspeed = { "sv_spectatormaxspeed", "500", 0, 0.0f, NULL };
cvar_t sv_airaccelerate = { "sv_airaccelerate", "10", FCVAR_SERVER, 0.0f, NULL };
cvar_t sv_wateraccelerate = { "sv_wateraccelerate", "10", FCVAR_SERVER, 0.0f, NULL };
cvar_t sv_waterfriction = { "sv_waterfriction", "1", FCVAR_SERVER, 0.0f, NULL };
cvar_t sv_zmax = { "sv_zmax", "4096", FCVAR_SPONLY, 0.0f, NULL };
cvar_t sv_wateramp = { "sv_wateramp", "0", 0, 0.0f, NULL };

void sv_cheats_hook_callback(cvar_t *cvar);
void mapcyclefile_hook_callback(cvar_t *cvar);
void sv_movevars_hook_callback(cvar_t *cvar);
void hostname_hook_callback(cvar_t *cvar);

cvarhook_t sv_cheats_hook = { sv_cheats_hook_callback, NULL, NULL };
cvarhook_t mapcyclefile_hook = { mapcyclefile_hook_callback, NULL, NULL };
cvarhook_t hostname_hook = { hostname_hook_callback, NULL, NULL };

//------------------------------------------------
// Movevars cvarhook declares
//------------------------------------------------

#define DECLARE_CVARHOOK_MOVEVARS(cvar)\
	cvarhook_t cvar##_hook = { sv_movevars_hook_callback, NULL, NULL }

#define CVARHOOK_MOVEVARS(cvar)\
	Cvar_HookVariable(cvar.name, &cvar##_hook);

DECLARE_CVARHOOK_MOVEVARS(sv_gravity);
DECLARE_CVARHOOK_MOVEVARS(sv_stopspeed);
DECLARE_CVARHOOK_MOVEVARS(sv_maxspeed);
DECLARE_CVARHOOK_MOVEVARS(sv_spectatormaxspeed);
DECLARE_CVARHOOK_MOVEVARS(sv_accelerate);
DECLARE_CVARHOOK_MOVEVARS(sv_airaccelerate);
DECLARE_CVARHOOK_MOVEVARS(sv_wateraccelerate);
DECLARE_CVARHOOK_MOVEVARS(sv_friction);
DECLARE_CVARHOOK_MOVEVARS(sv_edgefriction);
DECLARE_CVARHOOK_MOVEVARS(sv_waterfriction);
DECLARE_CVARHOOK_MOVEVARS(sv_bounce);
DECLARE_CVARHOOK_MOVEVARS(sv_stepsize);
DECLARE_CVARHOOK_MOVEVARS(sv_maxvelocity);
DECLARE_CVARHOOK_MOVEVARS(sv_zmax);
DECLARE_CVARHOOK_MOVEVARS(sv_wateramp);
DECLARE_CVARHOOK_MOVEVARS(sv_footsteps);
DECLARE_CVARHOOK_MOVEVARS(sv_rollangle);
DECLARE_CVARHOOK_MOVEVARS(sv_rollspeed);
DECLARE_CVARHOOK_MOVEVARS(sv_skycolor_r);
DECLARE_CVARHOOK_MOVEVARS(sv_skycolor_g);
DECLARE_CVARHOOK_MOVEVARS(sv_skycolor_b);
DECLARE_CVARHOOK_MOVEVARS(sv_skyvec_x);
DECLARE_CVARHOOK_MOVEVARS(sv_skyvec_y);
DECLARE_CVARHOOK_MOVEVARS(sv_skyvec_z);
DECLARE_CVARHOOK_MOVEVARS(sv_skyname);

cvar_t sv_skyname = { "sv_skyname", "desert", 0, 0.0f, NULL };
cvar_t mapcyclefile = { "mapcyclefile", "mapcycle.txt", 0, 0.0f, NULL };
cvar_t motdfile = { "motdfile", "motd.txt", 0, 0.0f, NULL };
cvar_t servercfgfile = { "servercfgfile", "server.cfg", 0, 0.0f, NULL };
cvar_t lservercfgfile = { "lservercfgfile", "listenserver.cfg", 0, 0.0f, NULL };
cvar_t logsdir = { "logsdir", "logs", 0, 0.0f, NULL };
cvar_t bannedcfgfile = { "bannedcfgfile", "banned.cfg", 0, 0.0f, NULL };

int g_userid = 1;

cvar_t rcon_password = { "rcon_password", "", 0, 0.0f, NULL };
cvar_t sv_enableoldqueries = { "sv_enableoldqueries", "0", 0, 0.0f, NULL };

cvar_t sv_instancedbaseline = { "sv_instancedbaseline", "1", 0, 0.0f, NULL };
cvar_t sv_contact = { "sv_contact", "", FCVAR_SERVER, 0.0f, NULL };
cvar_t sv_maxupdaterate = { "sv_maxupdaterate", "30.0", 0, 0.0f, NULL };
cvar_t sv_minupdaterate = { "sv_minupdaterate", "10.0", 0, 0.0f, NULL };
cvar_t sv_filterban = { "sv_filterban", "1", 0, 0.0f, NULL };
cvar_t sv_minrate = { "sv_minrate", "0", FCVAR_SERVER, 0.0f, NULL };
cvar_t sv_maxrate = { "sv_maxrate", "0", FCVAR_SERVER, 0.0f, NULL };
cvar_t sv_logrelay = { "sv_logrelay", "0", 0, 0.0f, NULL };

cvar_t violence_hblood = { "violence_hblood", "1", 0, 0.0f, NULL };
cvar_t violence_ablood = { "violence_ablood", "1", 0, 0.0f, NULL };
cvar_t violence_hgibs = { "violence_hgibs", "1", 0, 0.0f, NULL };
cvar_t violence_agibs = { "violence_agibs", "1", 0, 0.0f, NULL };
cvar_t sv_newunit = { "sv_newunit", "0", 0, 0.0f, NULL };

cvar_t sv_clienttrace = { "sv_clienttrace", "1", FCVAR_SERVER, 0.0f, NULL };
cvar_t sv_timeout = { "sv_timeout", "60", 0, 0.0f, NULL };
cvar_t sv_failuretime = { "sv_failuretime", "0.5", 0, 0.0f, NULL };
cvar_t sv_cheats = { "sv_cheats", "0", FCVAR_SERVER, 0.0f, NULL };
cvar_t sv_password = { "sv_password", "", FCVAR_SERVER | FCVAR_PROTECTED, 0.0f, NULL };
cvar_t sv_proxies = { "sv_proxies", "1", FCVAR_SERVER, 0.0f, NULL };
cvar_t sv_outofdatetime = { "sv_outofdatetime", "1800", 0, 0.0f, NULL };
cvar_t mapchangecfgfile = { "mapchangecfgfile", "", 0, 0.0f, NULL };

cvar_t sv_allow_download = { "sv_allowdownload", "1", 0, 0.0f, NULL };
cvar_t sv_send_logos = { "sv_send_logos", "1", 0, 0.0f, NULL };
cvar_t sv_send_resources = { "sv_send_resources", "1", 0, 0.0f, NULL };
cvar_t sv_log_singleplayer = { "sv_log_singleplayer", "0", 0, 0.0f, NULL };
cvar_t sv_logsecret = { "sv_logsecret", "0", 0, 0.0f, NULL };
cvar_t sv_log_onefile = { "sv_log_onefile", "0", 0, 0.0f, NULL };
cvar_t sv_logbans = { "sv_logbans", "0", 0, 0.0f, NULL };
cvar_t sv_allow_upload = { "sv_allowupload", "1", FCVAR_SERVER, 0.0f, NULL };
cvar_t sv_max_upload = { "sv_uploadmax", "0.5", FCVAR_SERVER, 0.0f, NULL };
cvar_t hpk_maxsize = { "hpk_maxsize", "4", FCVAR_ARCHIVE, 0.0f, NULL };
cvar_t sv_visiblemaxplayers = { "sv_visiblemaxplayers", "-1", 0, 0.0f, NULL };

cvar_t sv_downloadurl = { "sv_downloadurl", "", FCVAR_PROTECTED, 0.0f, NULL };
cvar_t sv_allow_dlfile = { "sv_allow_dlfile", "1", 0, 0.0f, NULL };
#ifdef REHLDS_FIXES
cvar_t sv_version = { "sv_version", "", FCVAR_SERVER, 0.0f, NULL };
#else
cvar_t sv_version = {"sv_version", "", 0, 0.0f, NULL};
#endif

cvar_t sv_tags = { "sv_tags", "", 0, 0.0f, NULL };

cvar_t sv_rcon_minfailures = { "sv_rcon_minfailures", "5", 0, 0.0f, NULL };
cvar_t sv_rcon_maxfailures = { "sv_rcon_maxfailures", "10", 0, 0.0f, NULL };
cvar_t sv_rcon_minfailuretime = { "sv_rcon_minfailuretime", "30", 0, 0.0f, NULL };
cvar_t sv_rcon_banpenalty = { "sv_rcon_banpenalty", "0", 0, 0.0f, NULL };

cvar_t scr_downloading = { "scr_downloading", "0", 0, 0.0f, NULL };

#ifdef REHLDS_FIXES
cvar_t sv_echo_unknown_cmd = { "sv_echo_unknown_cmd", "0", 0, 0.0f, NULL };
cvar_t sv_auto_precache_sounds_in_models = { "sv_auto_precache_sounds_in_models", "0", 0, 0.0f, nullptr };
cvar_t sv_delayed_spray_upload = { "sv_delayed_spray_upload", "0", 0, 0.0f, nullptr };
cvar_t sv_rehlds_force_dlmax = { "sv_rehlds_force_dlmax", "0", 0, 0.0f, nullptr };
cvar_t listipcfgfile = { "listipcfgfile", "listip.cfg", 0, 0.0f, nullptr };
cvar_t syserror_logfile = { "syserror_logfile", "sys_error.log", 0, 0.0f, nullptr };
cvar_t sv_rehlds_hull_centering = { "sv_rehlds_hull_centering", "0", 0, 0.0f, nullptr };
cvar_t sv_rcon_condebug = { "sv_rcon_condebug", "1", 0, 1.0f, nullptr };
cvar_t sv_rehlds_userinfo_transmitted_fields = { "sv_rehlds_userinfo_transmitted_fields", "", 0, 0.0f, nullptr };
cvar_t sv_rehlds_attachedentities_playeranimationspeed_fix = {"sv_rehlds_attachedentities_playeranimationspeed_fix", "0", 0, 0.0f, nullptr};
cvar_t sv_rehlds_local_gametime = {"sv_rehlds_local_gametime", "0", 0, 0.0f, nullptr};
cvar_t sv_rehlds_send_mapcycle = { "sv_rehlds_send_mapcycle", "0", 0, 0.0f, nullptr };
cvar_t sv_rehlds_maxclients_from_single_ip = { "sv_rehlds_maxclients_from_single_ip", "5", 0, 5.0f, nullptr };
cvar_t sv_use_entity_file = { "sv_use_entity_file", "0", 0, 0.0f, nullptr };
cvar_t sv_usercmd_custom_random_seed = { "sv_usercmd_custom_random_seed", "0", 0, 0.0f, nullptr };
cvar_t sv_rehlds_allow_large_sprays = { "sv_rehlds_allow_large_sprays", "1", 0, 1.0f, nullptr };
#endif

delta_t *SV_LookupDelta(char *name)
{
	delta_info_t *p = g_sv_delta;

	while (p)
	{
		if (!Q_stricmp(name, p->name))
		{
			return p->delta;
		}
		p = p->next;
	}

	Sys_Error("%s: Couldn't find delta for %s\n", __func__, name);
}

NOXREF void SV_DownloadingModules(void)
{
	NOXREFCHECK;

	char message[] = "Downloading Security Module from Speakeasy.net ...\n";
	Con_Printf(message);

#ifndef SWDS
	// TODO: Possibly some client-side code here
#endif // SWDS
}

void SV_GatherStatistics(void)
{
	int players = 0;

	if (g_psvs.next_cleartime < realtime)
	{
		SV_CountPlayers(&players);
		g_psvs.next_cleartime = realtime + 3600.0;
		Q_memset(&g_psvs.stats, 0, sizeof(g_psvs.stats));
		g_psvs.stats.maxusers = players;
		g_psvs.stats.minusers = players;
		return;
	}

	if (g_psvs.next_sampletime > realtime)
		return;

	SV_CountPlayers(&players);

	g_psvs.stats.num_samples++;
	g_psvs.next_sampletime = realtime + 60.0;
	g_psvs.stats.cumulative_occupancy += (players * 100.0 / g_psvs.maxclients);

	if (g_psvs.stats.num_samples >= 1)
		g_psvs.stats.occupancy = g_psvs.stats.cumulative_occupancy / g_psvs.stats.num_samples;

	if (g_psvs.stats.minusers > players)
		g_psvs.stats.minusers = players;
	else if (g_psvs.stats.maxusers < players)
		g_psvs.stats.maxusers = players;

	if ((g_psvs.maxclients - 1) <= players)
		g_psvs.stats.at_capacity++;
	if (players <= 1)
		g_psvs.stats.at_empty++;

	if (g_psvs.stats.num_samples >= 1)
	{
		g_psvs.stats.capacity_percent = g_psvs.stats.at_capacity * 100.0 / g_psvs.stats.num_samples;
		g_psvs.stats.empty_percent = g_psvs.stats.at_empty * 100.0 / g_psvs.stats.num_samples;
	}

	int c = 0;
	float v = 0.0f;
	client_t *cl = g_psvs.clients;

	for (int i = g_psvs.maxclients; i > 0; i--, cl++)
	{
		if (cl->active && !cl->fakeclient)
		{
			c++;
			v += cl->latency;
		}
	}

	if (c)
		v = v / c;

	g_psvs.stats.cumulative_latency += v;
	if (g_psvs.stats.num_samples >= 1)
		g_psvs.stats.average_latency = g_psvs.stats.cumulative_latency / g_psvs.stats.num_samples;
	if (g_psvs.stats.num_sessions >= 1)
		g_psvs.stats.average_session_len = g_psvs.stats.cumulative_sessiontime / g_psvs.stats.num_sessions;
}

void SV_DeallocateDynamicData(void)
{
	if (g_moved_edict)
		Mem_Free(g_moved_edict);
	if (g_moved_from)
		Mem_Free(g_moved_from);
	g_moved_edict = NULL;
	g_moved_from = NULL;
}

void SV_ReallocateDynamicData(void)
{
	if (!g_psv.max_edicts)
	{
		Con_DPrintf("%s: sv.max_edicts == 0\n", __func__);
		return;
	}

	int nSize = g_psv.max_edicts;

	if (g_moved_edict)
	{
		Con_Printf("Reallocate on moved_edict\n");
#ifdef REHLDS_FIXES
		Mem_Free(g_moved_edict);
#endif
	}
	g_moved_edict = (edict_t **)Mem_ZeroMalloc(sizeof(edict_t *) * nSize);

	if (g_moved_from)
	{
		Con_Printf("Reallocate on moved_from\n");
#ifdef REHLDS_FIXES
		Mem_Free(g_moved_from);
#endif
	}
	g_moved_from = (vec3_t *)Mem_ZeroMalloc(sizeof(vec3_t) * nSize);
}

void SV_AllocClientFrames(void)
{
	client_t *cl = g_psvs.clients;

	for (int i = 0; i < g_psvs.maxclientslimit; i++, cl++)
	{
		if (cl->frames)
		{
			Con_DPrintf("Allocating over frame pointer?\n");
#ifdef REHLDS_FIXES
			Mem_Free(cl->frames);
#endif
		}
		cl->frames = (client_frame_t *)Mem_ZeroMalloc(sizeof(client_frame_t) * SV_UPDATE_BACKUP);
	}
}

qboolean SV_IsPlayerIndex(int index)
{
	return (index >= 1 && index <= g_psvs.maxclients);
}

#ifdef _WIN32
qboolean __declspec(naked) SV_IsPlayerIndex_wrapped(int index)
{
	// Original SV_IsPlayerIndex in swds.dll doesn't modify ecx nor edx.
	// During the compilation of original swds.dll compiler was assuming that these registers wouldn't be modified during call to SV_IsPlayerIndex().
	// This is not true for code produced by msvc2013 (which uses ecx even in Release config). That's why we need a wrapper here that preserves ecx and edx before call to reversed SV_IsPlayerIndex().
	__asm
	{
		mov eax, dword ptr[esp + 4];
		push ecx;
		push edx;
		push eax;
		call SV_IsPlayerIndex;
		add esp, 4;
		pop edx;
		pop ecx;
		retn;
	}
}
#else // _WIN32
qboolean SV_IsPlayerIndex_wrapped(int index)
{
	return SV_IsPlayerIndex(index);
}
#endif // _WIN32

void SV_ClearPacketEntities(client_frame_t *frame)
{
	if (frame)
	{
		if (frame->entities.entities)
			Mem_Free(frame->entities.entities);
		frame->entities.entities = NULL;
		frame->entities.num_entities = 0;
	}
}

void SV_AllocPacketEntities(client_frame_t *frame, int numents)
{
	if (frame)
	{
#ifdef REHLDS_OPT_PEDANTIC
		frame->entities.num_entities = numents;

		// only alloc for max possible numents
		if (!frame->entities.entities)
			frame->entities.entities = (entity_state_t *)Mem_ZeroMalloc(sizeof(entity_state_t) * MAX_PACKET_ENTITIES);
#else // REHLDS_OPT_PEDANTIC
		if (frame->entities.entities)
			SV_ClearPacketEntities(frame);

		int allocatedslots = numents;
		if (numents < 1)
			allocatedslots = 1;

		frame->entities.num_entities = numents;
		frame->entities.entities = (entity_state_t *)Mem_ZeroMalloc(sizeof(entity_state_t) * allocatedslots);
#endif // REHLDS_OPT_PEDANTIC
	}
}

void SV_ClearFrames(client_frame_t **frames)
{
	client_frame_t *pframe = *frames;

	if (pframe)
	{
		for (int i = 0; i < SV_UPDATE_BACKUP; i++, pframe++)
		{
			SV_ClearPacketEntities(pframe);
			pframe->senttime = 0.0;
			pframe->ping_time = -1.0f;
		}

		Mem_Free(*frames);
		*frames = NULL;
	}
}

void SV_Serverinfo_f(void)
{
	if (Cmd_Argc() == 1)
	{
		Con_Printf("Server info settings:\n");
		Info_Print(Info_Serverinfo());
		return;
	}
	if (Cmd_Argc() != 3)
	{
		Con_Printf("usage: serverinfo [ <key> <value> ]\n");
		return;
	}
	if (Cmd_Argv(1)[0] == '*')
	{
		Con_Printf("Star variables cannot be changed.\n");
		return;
	}

#ifdef REHLDS_FIXES
	Info_SetValueForKey(Info_Serverinfo(), Cmd_Argv(1), Cmd_Argv(2), MAX_INFO_STRING);	// Do it right
#else // REHLDS_FIXES
	Info_SetValueForKey(Info_Serverinfo(), Cmd_Argv(1), Cmd_Argv(2), 512);
#endif // REHLDS_FIXES

	cvar_t *var = Cvar_FindVar(Cmd_Argv(1));
	if (var)
	{
		Z_Free(var->string);
		var->string = CopyString((char *)Cmd_Argv(2));
		var->value = Q_atof(var->string);
	}

	SV_BroadcastCommand("fullserverinfo \"%s\"\n", Info_Serverinfo());
}

void SV_Localinfo_f(void)
{
	if (Cmd_Argc() == 1)
	{
		Con_Printf("Local info settings:\n");
		Info_Print(localinfo);
		return;
	}
	if (Cmd_Argc() != 3)
	{
		Con_Printf("usage: localinfo [ <key> <value> ]\n");
		return;
	}
	if (Cmd_Argv(1)[0] == '*')
	{
		Con_Printf("Star variables cannot be changed.\n");
		return;
	}

	Info_SetValueForKey(localinfo, Cmd_Argv(1), Cmd_Argv(2), MAX_INFO_STRING * 128);
}

void SV_User_f(void)
{
	if (!g_psv.active)
	{
		Con_Printf("Can't 'user', not running a server\n");
		return;
	}
	if (Cmd_Argc() != 2)
	{
		Con_Printf("Usage: user <username / userid>\n");
		return;
	}

	int uid = Q_atoi(Cmd_Argv(1));
	client_t *cl = g_psvs.clients;

	for (int i = 0; i < g_psvs.maxclients; i++, cl++)
	{
		if (cl->active || cl->spawned || cl->connected)
		{
			if (!cl->fakeclient && cl->name[0])
			{
				if (cl->userid == uid || !Q_strcmp(cl->name, Cmd_Argv(1)))
				{
					Info_Print(cl->userinfo);
					return;
				}
			}
		}
	}

	Con_Printf("User not in server.\n");
}

void SV_Users_f(void)
{
	if (!g_psv.active)
	{
		Con_Printf("Can't 'users', not running a server\n");
		return;
	}

	Con_Printf("userid : uniqueid : name\n");
	Con_Printf("------ : ---------: ----\n");

	int c = 0;
	client_t *cl = g_psvs.clients;

	for (int i = 0; i < g_psvs.maxclients; i++, cl++)
	{
		if (cl->active || cl->spawned || cl->connected)
		{
			if (!cl->fakeclient && cl->name[0])
			{
				Con_Printf("%6i : %s : %s\n", cl->userid, SV_GetClientIDString(cl), cl->name);
				c++;
			}
		}
	}

	Con_Printf("%i users\n", c);
}

void SV_CountPlayers(int *clients)
{
	int count = 0;

	client_s *cl = g_psvs.clients;
	for (int i = 0; i < g_psvs.maxclients; i++, cl++)
	{
		if (cl->active | cl->spawned | cl->connected)
			count++;
	}

	*clients = count;
}

void SV_CountProxies(int *proxies)
{
	*proxies = 0;
	client_s *cl = g_psvs.clients;

	for (int i = 0; i < g_psvs.maxclients; i++, cl++)
	{
		if (cl->active || cl->spawned || cl->connected)
		{
			if (cl->proxy)
				(*proxies)++;
		}
	}
}

void SV_FindModelNumbers(void)
{
	sv_playermodel = -1;

	for (int i = 0; i < MAX_MODELS; i++)
	{
		if (!g_psv.model_precache[i])
			break;

		// use case-sensitive names to increase performance
#ifdef REHLDS_FIXES
		if (!Q_strcmp(g_psv.model_precache[i], "models/player.mdl"))
			sv_playermodel = i;
#else
		if (!Q_stricmp(g_psv.model_precache[i], "models/player.mdl"))
			sv_playermodel = i;
#endif
	}
}

void SV_StartParticle(const vec_t *org, const vec_t *dir, int color, int count)
{
	if (g_psv.datagram.cursize + 16 <= g_psv.datagram.maxsize)
	{
		MSG_WriteByte(&g_psv.datagram, svc_particle);
		MSG_WriteCoord(&g_psv.datagram, org[0]);
		MSG_WriteCoord(&g_psv.datagram, org[1]);
		MSG_WriteCoord(&g_psv.datagram, org[2]);

		for (int i = 0; i < 3; i++)
		{
			MSG_WriteChar(&g_psv.datagram, Q_clamp((int)(dir[i] * 16.0f), -128, 127));
		}

		MSG_WriteByte(&g_psv.datagram, count);
		MSG_WriteByte(&g_psv.datagram, color);
	}
}

void SV_StartSound(int recipients, edict_t *entity, int channel, const char *sample, int volume, float attenuation, int fFlags, int pitch)
{
	g_RehldsHookchains.m_SV_StartSound.callChain(SV_StartSound_internal, recipients, entity, channel, sample, volume, attenuation, fFlags, pitch);
}

void EXT_FUNC SV_StartSound_internal(int recipients, edict_t *entity, int channel, const char *sample, int volume, float attenuation, int fFlags, int pitch)
{
	vec3_t origin;

	for (int i = 0; i < 3; i++)
	{
		origin[i] = (entity->v.maxs[i] + entity->v.mins[i]) * 0.5f + entity->v.origin[i];
	}

	if (!SV_BuildSoundMsg(entity, channel, sample, volume, attenuation, fFlags, pitch, origin, &g_psv.multicast))
	{
		return;
	}

	int flags = 0;
	if (recipients == 1)
	{
		flags = MSG_FL_ONE;
	}

	qboolean sendPAS = channel != CHAN_STATIC && !(fFlags & SND_FL_STOP);
	if (sendPAS)
	{
		SV_Multicast(entity, origin, flags | MSG_FL_PAS, FALSE);
	}
	else
	{
		if (Host_IsSinglePlayerGame())
			SV_Multicast(entity, origin, flags | MSG_FL_BROADCAST, FALSE);
		else
			SV_Multicast(entity, origin, flags | MSG_FL_BROADCAST, TRUE);
	}
}

qboolean SV_BuildSoundMsg(edict_t *entity, int channel, const char *sample, int volume, float attenuation, int fFlags, int pitch, const float *origin, sizebuf_t *buffer)
{
	int sound_num;
	int field_mask;

	if (volume < 0 || volume > 255)
	{
		Con_Printf("%s: volume = %i\n", __func__, volume);
		volume = (volume < 0) ? 0 : 255;
	}
	if (attenuation < 0.0f || attenuation > 4.0f)
	{
		Con_Printf("%s: attenuation = %f\n", __func__, attenuation);
		attenuation = (attenuation < 0.0f) ? 0.0f : 4.0f;
	}
	if (channel < 0 || channel > 7)
	{
		Con_Printf("%s: channel = %i\n", __func__, channel);
		channel = (channel < 0) ? CHAN_AUTO : CHAN_NETWORKVOICE_BASE;
	}
	if (pitch < 0 || pitch > 255)
	{
		Con_Printf("%s: pitch = %i\n", __func__, pitch);
		pitch = (pitch < 0) ? 0 : 255;
	}

	field_mask = fFlags;

	if (*sample == '!')
	{
		field_mask |= SND_FL_SENTENCE;
		sound_num = Q_atoi(sample + 1);
		if (sound_num >= CVOXFILESENTENCEMAX)
		{
			Con_Printf("%s: invalid sentence number: %s\n", __func__, sample + 1);
			return FALSE;
		}
	}
	else if (*sample == '#')
	{
		field_mask |= SND_FL_SENTENCE;
		sound_num = Q_atoi(sample + 1) + CVOXFILESENTENCEMAX;
	}
	else
	{
		sound_num = SV_LookupSoundIndex(sample);
		if (!sound_num || !g_psv.sound_precache[sound_num])
		{
			Con_Printf("%s: %s not precached (%d)\n", __func__, sample, sound_num);
			return FALSE;
		}
	}

	int ent = NUM_FOR_EDICT(entity);

	if (volume != DEFAULT_SOUND_PACKET_VOLUME)
		field_mask |= SND_FL_VOLUME;
	if (attenuation != DEFAULT_SOUND_PACKET_ATTENUATION)
		field_mask |= SND_FL_ATTENUATION;
	if (pitch != DEFAULT_SOUND_PACKET_PITCH)
		field_mask |= SND_FL_PITCH;
	if (sound_num > 255)
		field_mask |= SND_FL_LARGE_INDEX;

	MSG_WriteByte(buffer, svc_sound);
	MSG_StartBitWriting(buffer);
	MSG_WriteBits(field_mask, 9);
	if (field_mask & SND_FL_VOLUME)
		MSG_WriteBits(volume, 8);
	if (field_mask & SND_FL_ATTENUATION)
		MSG_WriteBits((uint32)(attenuation * 64.0f), 8);
	MSG_WriteBits(channel, 3);
	MSG_WriteBits(ent, MAX_EDICT_BITS);
	MSG_WriteBits(sound_num, (field_mask & SND_FL_LARGE_INDEX) ? 16 : 8);
	MSG_WriteBitVec3Coord(origin);
	if (field_mask & SND_FL_PITCH)
		MSG_WriteBits(pitch, 8);
	MSG_EndBitWriting(buffer);

	return TRUE;
}

int SV_HashString(const char *string, int iBounds)
{
	unsigned int hash = 0;
	const char *cc = string;

	while (*cc)
	{
		hash = tolower(*cc) + 2 * hash;
		++cc;
	}
	return hash % iBounds;
}

int EXT_FUNC SV_LookupSoundIndex(const char *sample)
{
	int index;

	if (!g_psv.sound_precache_hashedlookup_built)
	{
		if (g_psv.state == ss_loading)
		{
			for (index = 1; index < MAX_SOUNDS && g_psv.sound_precache[index]; index++) // TODO: why from 1?
			{
				if (!Q_stricmp(sample, g_psv.sound_precache[index]))
					return index;
			}
			return 0;
		}
		SV_BuildHashedSoundLookupTable();
	}

	int starting_index = SV_HashString(sample, 1023);
	index = starting_index;
	while (g_psv.sound_precache_hashedlookup[index])
	{
		if (!Q_stricmp(sample, g_psv.sound_precache[g_psv.sound_precache_hashedlookup[index]]))
			return g_psv.sound_precache_hashedlookup[index];

		index++;
		if (index >= MAX_SOUNDS_HASHLOOKUP_SIZE)
			index = 0;
		if (index == starting_index)
			return 0;
	}
	return 0;
}

void SV_BuildHashedSoundLookupTable(void)
{
	Q_memset(g_psv.sound_precache_hashedlookup, 0, sizeof(g_psv.sound_precache_hashedlookup));

	for (int sound_num = 0; sound_num < MAX_SOUNDS; sound_num++)
	{
		if (!g_psv.sound_precache[sound_num])
			break;

		SV_AddSampleToHashedLookupTable(g_psv.sound_precache[sound_num], sound_num);
	}

	g_psv.sound_precache_hashedlookup_built = TRUE;
}

void SV_AddSampleToHashedLookupTable(const char *pszSample, int iSampleIndex)
{
	int starting_index = SV_HashString(pszSample, MAX_SOUNDS_HASHLOOKUP_SIZE);
	int index = starting_index;
	while (g_psv.sound_precache_hashedlookup[index])
	{
		index++;
		hashstrings_collisions++;

		if (index >= MAX_SOUNDS_HASHLOOKUP_SIZE)
			index = 0;

		if (index == starting_index)
			Sys_Error("%s: NO FREE SLOTS IN SOUND LOOKUP TABLE", __func__);
	}

	g_psv.sound_precache_hashedlookup[index] = iSampleIndex;
}

qboolean SV_ValidClientMulticast(client_t *client, int soundLeaf, int to)
{
	if (Host_IsSinglePlayerGame() || client->proxy)
	{
		return TRUE;
	}

	int destination = to & ~(MSG_FL_ONE);
	if (destination == MSG_FL_BROADCAST)
	{
		return TRUE;
	}

	unsigned char* mask;
	if (destination == MSG_FL_PVS)
	{
		mask = CM_LeafPVS(soundLeaf);
	}
	else
	{
		if (destination == MSG_FL_PAS)
		{
			mask = CM_LeafPAS(soundLeaf);
		}
		else
		{
			Con_Printf("MULTICAST: Error %d!\n", to);
			return FALSE;
		}
	}

	if (!mask)
	{
		return TRUE;
	}

	int bitNumber = SV_PointLeafnum(client->edict->v.origin);
	if (mask[(bitNumber - 1) >> 3] & (1 << ((bitNumber - 1) & 7)))
	{
		return TRUE;
	}

	return FALSE;
}

void SV_Multicast(edict_t *ent, vec_t *origin, int to, qboolean reliable)
{
	client_t *save = host_client;
	int leafnum = SV_PointLeafnum(origin);
	if (ent && !(host_client && host_client->edict == ent))
	{
		for (int i = 0; i < g_psvs.maxclients; i++)
		{
			if (g_psvs.clients[i].edict == ent)
			{
				host_client = &g_psvs.clients[i];
				break;
			}
		}
	}

	for (int i = 0; i < g_psvs.maxclients; i++)
	{
		client_t *client = &g_psvs.clients[i];
		if (!client->active)
			continue;

		if ((to & MSG_FL_ONE) && client == host_client)
			continue;

		if (ent && ent->v.groupinfo != 0 && client->edict->v.groupinfo != 0)
		{
			if (g_groupop)
			{
				if (g_groupop == GROUP_OP_NAND && (ent->v.groupinfo & client->edict->v.groupinfo))
					continue;
			}
			else
			{
				if (!(ent->v.groupinfo & client->edict->v.groupinfo))
					continue;
			}
		}

		if (SV_ValidClientMulticast(client, leafnum, to))
		{
			sizebuf_t *pBuffer = &client->netchan.message;
			if (!reliable)
				pBuffer = &client->datagram;

#ifdef REHLDS_FIXES
			if (pBuffer->cursize + g_psv.multicast.cursize <= pBuffer->maxsize)	// TODO: Should it be <= ? I think so.
#else // REHLDS_FIXES
			if (pBuffer->cursize + g_psv.multicast.cursize < pBuffer->maxsize)
#endif // REHLDS_FIXES
				SZ_Write(pBuffer, g_psv.multicast.data, g_psv.multicast.cursize);
		}
		else
		{
			gPacketSuppressed += g_psv.multicast.cursize;
		}
	}

	SZ_Clear(&g_psv.multicast);
	host_client = save;
}

void SV_WriteMovevarsToClient(sizebuf_t *message, movevars_t *movevars)
{
	MSG_WriteByte(message, svc_newmovevars);
	MSG_WriteFloat(message, movevars->gravity);
	MSG_WriteFloat(message, movevars->stopspeed);
	MSG_WriteFloat(message, movevars->maxspeed);
	MSG_WriteFloat(message, movevars->spectatormaxspeed);
	MSG_WriteFloat(message, movevars->accelerate);
	MSG_WriteFloat(message, movevars->airaccelerate);
	MSG_WriteFloat(message, movevars->wateraccelerate);
	MSG_WriteFloat(message, movevars->friction);
	MSG_WriteFloat(message, movevars->edgefriction);
	MSG_WriteFloat(message, movevars->waterfriction);
	MSG_WriteFloat(message, movevars->entgravity);
	MSG_WriteFloat(message, movevars->bounce);
	MSG_WriteFloat(message, movevars->stepsize);
	MSG_WriteFloat(message, movevars->maxvelocity);
	MSG_WriteFloat(message, movevars->zmax);
	MSG_WriteFloat(message, movevars->waveHeight);
	MSG_WriteByte(message, movevars->footsteps != 0);
	MSG_WriteFloat(message, movevars->rollangle);
	MSG_WriteFloat(message, movevars->rollspeed);
	MSG_WriteFloat(message, movevars->skycolor_r);
	MSG_WriteFloat(message, movevars->skycolor_g);
	MSG_WriteFloat(message, movevars->skycolor_b);
	MSG_WriteFloat(message, movevars->skyvec_x);
	MSG_WriteFloat(message, movevars->skyvec_y);
	MSG_WriteFloat(message, movevars->skyvec_z);
	MSG_WriteString(message, movevars->skyName);
}

void EXT_FUNC SV_WriteDeltaDescriptionsToClient(sizebuf_t *msg)
{
	int i, c;

	delta_description_t nulldesc;
	Q_memset(&nulldesc, 0, sizeof(nulldesc));

	for (delta_info_t *p = g_sv_delta; p != NULL; p = p->next)
	{
		MSG_WriteByte(msg, svc_deltadescription);
		MSG_WriteString(msg, p->name);
		MSG_StartBitWriting(msg);

		c = p->delta->fieldCount;

		MSG_WriteBits(c, 16);

		for (i = 0; i < c; i++)
		{
			DELTA_WriteDelta((byte *)&nulldesc, (byte *)&p->delta->pdd[i], TRUE, (delta_t *)&g_MetaDelta, NULL);
		}

		MSG_EndBitWriting(msg);
	}
}

void sv_movevars_hook_callback(cvar_t *cvar)
{
	SV_SetMoveVars(&sv_movevars);
}

void SV_SetMoveVars(movevars_t *movevars)
{
	movevars->entgravity		= 1.0f;
	movevars->gravity			= sv_gravity.value;
	movevars->stopspeed			= sv_stopspeed.value;
	movevars->maxspeed			= sv_maxspeed.value;
	movevars->spectatormaxspeed	= sv_spectatormaxspeed.value;
	movevars->accelerate		= sv_accelerate.value;
	movevars->airaccelerate		= sv_airaccelerate.value;
	movevars->wateraccelerate	= sv_wateraccelerate.value;
	movevars->friction			= sv_friction.value;
	movevars->edgefriction		= sv_edgefriction.value;
	movevars->waterfriction		= sv_waterfriction.value;
	movevars->bounce			= sv_bounce.value;
	movevars->stepsize			= sv_stepsize.value;
	movevars->maxvelocity		= sv_maxvelocity.value;
	movevars->zmax				= sv_zmax.value;
	movevars->waveHeight		= sv_wateramp.value;
	movevars->footsteps			= sv_footsteps.value;
	movevars->rollangle			= sv_rollangle.value;
	movevars->rollspeed			= sv_rollspeed.value;
	movevars->skycolor_r		= sv_skycolor_r.value;
	movevars->skycolor_g		= sv_skycolor_g.value;
	movevars->skycolor_b		= sv_skycolor_b.value;
	movevars->skyvec_x			= sv_skyvec_x.value;
	movevars->skyvec_y			= sv_skyvec_y.value;
	movevars->skyvec_z			= sv_skyvec_z.value;

	Q_strncpy(movevars->skyName, sv_skyname.string, sizeof(movevars->skyName) - 1);
	movevars->skyName[sizeof(movevars->skyName) - 1] = 0;
}

void EXT_FUNC SV_SendServerinfo_mod(sizebuf_t *msg, IGameClient* cl)
{
	SV_SendServerinfo_internal(msg, cl->GetClient());
}

void SV_SendServerinfo(sizebuf_t *msg, client_t *client)
{
	g_RehldsHookchains.m_SV_SendServerinfo.callChain(SV_SendServerinfo_mod, msg, GetRehldsApiClient(client));
}

void SV_SendServerinfo_internal(sizebuf_t *msg, client_t *client)
{
	char message[2048];

	if (developer.value != 0.0f || g_psvs.maxclients > 1)
	{
		MSG_WriteByte(msg, svc_print);
		Q_snprintf(message, ARRAYSIZE(message), "%c\nBUILD %d SERVER (%i CRC)\nServer # %i\n", 2, build_number(), 0, g_psvs.spawncount);
		MSG_WriteString(msg, message);
	}

	MSG_WriteByte(msg, svc_serverinfo);
	MSG_WriteLong(msg, PROTOCOL_VERSION);
	MSG_WriteLong(msg, g_psvs.spawncount);

	int playernum = NUM_FOR_EDICT(client->edict) - 1;
	int mungebuffer = g_psv.worldmapCRC;

	COM_Munge3((byte *)&mungebuffer, sizeof(mungebuffer), (-1 - playernum) & 0xFF);
	MSG_WriteLong(msg, mungebuffer);

	MSG_WriteBuf(msg, sizeof(g_psv.clientdllmd5), g_psv.clientdllmd5);
	MSG_WriteByte(msg, g_psvs.maxclients);
	MSG_WriteByte(msg, playernum);

	if (coop.value == 0.0f && deathmatch.value != 0.0f)
		MSG_WriteByte(msg, 1);
	else
		MSG_WriteByte(msg, 0);

	const char *pszGameDir = message;

#ifdef REHLDS_FIXES
	// Give the client a chance to connect in to the server with different game
	const char *gd = Info_ValueForKey(client->userinfo, "_gd");
	if (gd[0])
		pszGameDir = gd;
	else
#endif
		COM_FileBase(com_gamedir, message);

	MSG_WriteString(msg, pszGameDir);
	// KTP: direct host_name.string instead of Cvar_VariableString hash lookup
	MSG_WriteString(msg, host_name.string);
	MSG_WriteString(msg, g_psv.modelname);

#ifdef REHLDS_FIXES
	if (sv_rehlds_send_mapcycle.value)
	{
		int len = 0;
		unsigned char *mapcyclelist = COM_LoadFileForMe(mapcyclefile.string, &len);
		if (mapcyclelist && len)
		{
			// Trim to 8190 (see MSG_ReadString, also 1 less than expected), otherwise client will be unable to parse message
			if (len > 8190)
				mapcyclelist[8190] = 0;

			MSG_WriteString(msg, (const char *)mapcyclelist);
		}
		else
		{
			MSG_WriteString(msg, "mapcycle failure");
		}
		// FIXED: Mem leak.
		if (mapcyclelist)
		{
			COM_FreeFile(mapcyclelist);
		}
	}
	else
	{
		MSG_WriteString(msg, "");
	}
#else // REHLDS_FIXES
	int len = 0;
	unsigned char *mapcyclelist = COM_LoadFileForMe(mapcyclefile.string, &len);
	if (mapcyclelist && len)
	{
		MSG_WriteString(msg, (const char *)mapcyclelist);
		COM_FreeFile(mapcyclelist);
	}
	else
	{
		MSG_WriteString(msg, "mapcycle failure");
	}
#endif // REHLDS_FIXES

	// isVAC2Secure
	MSG_WriteByte(msg, 0);

	MSG_WriteByte(msg, svc_sendextrainfo);
	MSG_WriteString(msg, com_clientfallback);
	MSG_WriteByte(msg, sv_cheats.value != 0);

	SV_WriteDeltaDescriptionsToClient(msg);
	SV_SetMoveVars(&sv_movevars);
	SV_WriteMovevarsToClient(msg, &sv_movevars);

	MSG_WriteByte(msg, svc_cdtrack);
	MSG_WriteByte(msg, gGlobalVariables.cdAudioTrack);
	MSG_WriteByte(msg, gGlobalVariables.cdAudioTrack);
	MSG_WriteByte(msg, svc_setview);
	MSG_WriteShort(msg, playernum + 1);

	client->spawned = FALSE;
	client->connected = TRUE;
	client->fully_connected = FALSE;
	client->movevars = sv_movevars;
}

void SV_SendResources(sizebuf_t *msg)
{
	g_RehldsHookchains.m_SV_SendResources.callChain(SV_SendResources_internal, msg);
}

void EXT_FUNC SV_SendResources_internal(sizebuf_t *msg)
{
	unsigned char nullbuffer[32];
	Q_memset(nullbuffer, 0, sizeof(nullbuffer));

	MSG_WriteByte(msg, svc_resourcerequest);
	MSG_WriteLong(msg, g_psvs.spawncount);
	MSG_WriteLong(msg, 0);

	if (sv_downloadurl.string && sv_downloadurl.string[0] != 0 && Q_strlen(sv_downloadurl.string) < 129)
	{
		MSG_WriteByte(msg, svc_resourcelocation);
		MSG_WriteString(msg, sv_downloadurl.string);
	}

	MSG_WriteByte(msg, svc_resourcelist);
	MSG_StartBitWriting(msg);
	MSG_WriteBits(g_psv.num_resources, RESOURCE_INDEX_BITS);

#ifdef REHLDS_FIXES
	resource_t *r = g_rehlds_sv.resources;
#else // REHLDS_FIXES
	resource_t *r = g_psv.resourcelist;
#endif
	for (int i = 0; i < g_psv.num_resources; i++, r++)
	{
		MSG_WriteBits(r->type, 4);
		MSG_WriteBitString(r->szFileName);
		MSG_WriteBits(r->nIndex, RESOURCE_INDEX_BITS);
		MSG_WriteBits(r->nDownloadSize, 24);
		MSG_WriteBits(r->ucFlags & (RES_WASMISSING | RES_FATALIFMISSING), 3);

		if (r->ucFlags & RES_CUSTOM)
		{
			MSG_WriteBitData(r->rgucMD5_hash, sizeof(r->rgucMD5_hash));
		}

		if (!Q_memcmp(r->rguc_reserved, nullbuffer, sizeof(r->rguc_reserved)))
		{
			MSG_WriteBits(0, 1);
		}
		else
		{
			MSG_WriteBits(1, 1);
			MSG_WriteBitData(r->rguc_reserved, sizeof(r->rguc_reserved));
		}
	}

	SV_SendConsistencyList(msg);
	MSG_EndBitWriting(msg);
}

void SV_WriteClientdataToMessage(client_t *client, sizebuf_t *msg)
{
	edict_t *ent = client->edict;
	client_frame_t *frame = &client->frames[SV_UPDATE_MASK & client->netchan.outgoing_sequence];
	int bits = (SV_UPDATE_MASK & host_client->delta_sequence);

	frame->senttime = realtime;
	frame->ping_time = -1.0f;

	if (client->chokecount)
	{
		MSG_WriteByte(msg, svc_choke);
		client->chokecount = 0;
	}

	if (ent->v.fixangle)
	{
		if (ent->v.fixangle == 2)
		{
			MSG_WriteByte(msg, svc_addangle);
			MSG_WriteHiresAngle(msg, ent->v.avelocity[1]);
			ent->v.avelocity[1] = 0;
		}
		else
		{
			MSG_WriteByte(msg, svc_setangle);
			MSG_WriteHiresAngle(msg, ent->v.angles[0]);
			MSG_WriteHiresAngle(msg, ent->v.angles[1]);
			MSG_WriteHiresAngle(msg, ent->v.angles[2]);
		}
		ent->v.fixangle = 0;
	}

	Q_memset(&frame->clientdata, 0, sizeof(frame->clientdata));
	gEntityInterface.pfnUpdateClientData(ent, host_client->lw != 0, &frame->clientdata);

	MSG_WriteByte(msg, svc_clientdata);

	if (client->proxy)
		return;

	MSG_StartBitWriting(msg);

	clientdata_t baseline;
	Q_memset(&baseline, 0, sizeof(baseline));

	clientdata_t *from = &baseline;
	clientdata_t *to = &frame->clientdata;

	if (host_client->delta_sequence == -1)
	{
		MSG_WriteBits(0, 1);
	}
	else
	{
		MSG_WriteBits(1, 1);
		MSG_WriteBits(host_client->delta_sequence, 8);
		from = &host_client->frames[bits].clientdata;
	}

	DELTA_WriteDelta((byte *)from, (byte *)to, TRUE, (delta_t *)g_pclientdelta, NULL);

	if (host_client->lw && gEntityInterface.pfnGetWeaponData(host_client->edict, frame->weapondata))
	{
		weapon_data_t wbaseline;
		Q_memset(&wbaseline, 0, sizeof(wbaseline));

		weapon_data_t *fdata = NULL;
		weapon_data_t *tdata = frame->weapondata;

		for (int i = 0; i < 64; i++, tdata++)
		{
#ifdef REHLDS_FIXES
			// So, HL and CS games send absolute gametime in these vars, DMC and Ricochet games don't send absolute gametime
			// TODO: idk about other games
			// FIXME: there is a loss of precision, because gamedll has already written float gametime in them
			if (sv_rehlds_local_gametime.value != 0.0f)
			{
				auto convertGlobalGameTimeToLocal =
					[](float &globalGameTime)
				{
					if (globalGameTime > 0.0f)
						globalGameTime -= (float)g_GameClients[host_client - g_psvs.clients]->GetLocalGameTimeBase();
				};
				if (g_eGameType == GT_CStrike || g_eGameType == GT_CZero)
					convertGlobalGameTimeToLocal(std::ref(tdata->m_fAimedDamage));
				if (g_eGameType == GT_HL1 || g_eGameType == GT_CStrike || g_eGameType == GT_CZero)
				{
					convertGlobalGameTimeToLocal(std::ref(tdata->fuser2));
					convertGlobalGameTimeToLocal(std::ref(tdata->fuser3));
				}
			}
#endif

			if (host_client->delta_sequence == -1)
				fdata = &wbaseline;
			else
				fdata = &host_client->frames[bits].weapondata[i];

			if (DELTA_CheckDelta((byte *)fdata, (byte *)tdata, g_pweapondelta))
			{
				MSG_WriteBits(1, 1);
				MSG_WriteBits(i, 6);

#if defined (REHLDS_OPT_PEDANTIC) || defined (REHLDS_FIXES)
				// all calculations are already done
				_DELTA_WriteDelta((byte *)fdata, (byte *)tdata, TRUE, g_pweapondelta, NULL, TRUE);
#else
				DELTA_WriteDelta((byte *)fdata, (byte *)tdata, TRUE, g_pweapondelta, NULL);
#endif
			}
		}
	}

	MSG_WriteBits(0, 1);
	MSG_EndBitWriting(msg);
}

void SV_WriteSpawn(sizebuf_t *msg)
{
	int i = 0;
	client_t *client = g_psvs.clients;

	// KTP: Sub-phase profiling within SV_WriteSpawn (use global set in SV_Frame_Internal)
	bool ktp_ws_prof = g_ktp_profiling_enabled;
	double ktp_ws_t0 = 0.0, ktp_ws_t1 = 0.0, ktp_ws_t2 = 0.0, ktp_ws_t3 = 0.0, ktp_ws_t4 = 0.0;
	bool ktp_ws_hltv = (host_client->proxy != 0);

	if (ktp_ws_prof) ktp_ws_t0 = Sys_FloatTime();

#ifdef REHLDS_FIXES
	// do it before PutInServer to allow mods send messages from forward
	SZ_Clear(&host_client->netchan.message);
	SZ_Clear(&host_client->datagram);
#endif // REHLDS_FIXES

	if (g_psv.loadgame)
	{
		if (host_client->proxy)
		{
			Con_Printf("ERROR! Spectator mode doesn't work with saved game.\n");
			return;
		}
		g_psv.paused = FALSE;
		SV_KtpPauseEpisodeReset();
	}
	else
	{
		g_psv.state = ss_loading;
		ReleaseEntityDLLFields(sv_player);

		Q_memset(&sv_player->v, 0, sizeof(sv_player->v));
		InitEntityDLLFields(sv_player);

		sv_player->v.colormap = NUM_FOR_EDICT(sv_player);
		sv_player->v.netname = host_client->name - pr_strings;

		if (host_client->proxy)
			sv_player->v.flags |= FL_PROXY;

		gGlobalVariables.time = g_psv.time;
		gEntityInterface.pfnClientPutInServer(sv_player);
		g_psv.state = ss_active;

#ifdef REHLDS_FIXES
		// Client was kicked in ClientPutInServer
		if (!host_client->connected)
			return;
#endif // REHLDS_FIXES
	}

	if (ktp_ws_prof) ktp_ws_t1 = Sys_FloatTime(); // After game DLL init

#ifndef REHLDS_FIXES
	SZ_Clear(&host_client->netchan.message);
	SZ_Clear(&host_client->datagram);
#endif // REHLDS_FIXES

	MSG_WriteByte(msg, svc_time);
#ifdef REHLDS_FIXES
	if (sv_rehlds_local_gametime.value != 0.0f)
	{
		MSG_WriteFloat(msg, (float)g_GameClients[host_client - g_psvs.clients]->GetLocalGameTime());
	}
	else
#endif
	{
		MSG_WriteFloat(msg, g_psv.time);
	}

	host_client->sendinfo = TRUE;

	for (i = 0; i < g_psvs.maxclients; i++, client++)
	{
		if (client == host_client || client->active || client->connected || client->spawned)
			SV_FullClientUpdate(client, msg);
	}

	if (ktp_ws_prof) ktp_ws_t2 = Sys_FloatTime(); // After client updates

	for (i = 0; i < ARRAYSIZE( g_psv.lightstyles ); i++)
	{
		MSG_WriteByte(msg, svc_lightstyle);
		MSG_WriteByte(msg, i);
		MSG_WriteString(msg, g_psv.lightstyles[i]);
	}

	if (!host_client->proxy)
	{
		MSG_WriteByte(msg, svc_setangle);
		MSG_WriteHiresAngle(msg, sv_player->v.v_angle[0]);
		MSG_WriteHiresAngle(msg, sv_player->v.v_angle[1]);
		MSG_WriteHiresAngle(msg, 0.0f);
		SV_WriteClientdataToMessage(host_client, msg);
#ifndef SWDS
		if (g_psv.loadgame)
		{
			// TODO: add client code
		}
#endif // SWDS
	}

	if (ktp_ws_prof) ktp_ws_t3 = Sys_FloatTime(); // After lightstyles + clientdata

	if (SV_KtpSpawnNeedsPauseNotice())
	{
		MSG_WriteByte(msg, svc_setpause);
		MSG_WriteByte(msg, 1);
	}

	MSG_WriteByte(msg, svc_signonnum);
	MSG_WriteByte(msg, 1);

	host_client->connecttime = 0.0;
	host_client->ignorecmdtime = 0.0;
	host_client->cmdtime = 0.0;
	host_client->active = TRUE;
	host_client->spawned = TRUE;
	host_client->connected = TRUE;
	host_client->fully_connected = FALSE;

#ifdef REHLDS_FIXES
	g_GameClients[host_client - g_psvs.clients]->SetSpawnedOnce(true);
#endif // REHLDS_FIXES

	NotifyDedicatedServerUI("UpdatePlayers");

	if (ktp_ws_prof) ktp_ws_t4 = Sys_FloatTime(); // End

	// KTP: Log WriteSpawn sub-phases when total > 1ms
	if (ktp_ws_prof)
	{
		double ws_total_ms = (ktp_ws_t4 - ktp_ws_t0) * 1000.0;
		if (ws_total_ms > 1.0)
		{
			double gamedll_ms   = (ktp_ws_t1 - ktp_ws_t0) * 1000.0;
			double clients_ms   = (ktp_ws_t2 - ktp_ws_t1) * 1000.0;
			double lightstyl_ms = (ktp_ws_t3 - ktp_ws_t2) * 1000.0;
			double finalize_ms  = (ktp_ws_t4 - ktp_ws_t3) * 1000.0;

			Log_Printf("[KTP_WRITESPAWN] client=%d(%s) hltv=%d total=%.3fms gamedll=%.3fms clients=%.3fms light+data=%.3fms finalize=%.3fms\n",
				host_client - g_psvs.clients, host_client->name,
				ktp_ws_hltv ? 1 : 0,
				ws_total_ms, gamedll_ms, clients_ms, lightstyl_ms, finalize_ms);
		}
	}
}

void EXT_FUNC SV_SendUserReg(sizebuf_t *msg)
{
	for (UserMsg *pMsg = sv_gpNewUserMsgs; pMsg; pMsg = pMsg->next)
	{
		MSG_WriteByte(msg, svc_newusermsg);
		MSG_WriteByte(msg, pMsg->iMsg);
		MSG_WriteByte(msg, pMsg->iSize);
		MSG_WriteLong(msg, *(int *)&pMsg->szName[0]);
		MSG_WriteLong(msg, *(int *)&pMsg->szName[4]);
		MSG_WriteLong(msg, *(int *)&pMsg->szName[8]);
		MSG_WriteLong(msg, *(int *)&pMsg->szName[12]);
	}
}

void SV_New_f(void)
{
	int i;
	client_t *client;
	unsigned char data[NET_MAX_PAYLOAD];
	sizebuf_t msg;
	edict_t *ent;
	char szRejectReason[128];
	char szAddress[256];
	char szName[64];

	Q_memset(&msg, 0, sizeof(msg));
	msg.buffername = "New Connection";
	msg.data = data;
	msg.maxsize = sizeof(data);
	msg.cursize = 0;
	msg.flags = SIZEBUF_CHECK_OVERFLOW;

	// Not valid on the client
	if (cmd_source == src_command)
	{
		return;
	}

	if ((host_client->hasusrmsgs && host_client->m_bSentNewResponse) || (!host_client->active && host_client->spawned))
	{
		return;
	}

	ent = host_client->edict;

	host_client->connected = TRUE;
	host_client->connection_started = realtime;
#ifdef REHLDS_FIXES
	g_GameClients[host_client - g_psvs.clients]->SetupLocalGameTime();
#endif
	host_client->m_sendrescount = 0;

	SZ_Clear(&host_client->netchan.message);
	SZ_Clear(&host_client->datagram);

	Netchan_Clear(&host_client->netchan);

	SV_SendServerinfo(&msg, host_client);

	if (sv_gpUserMsgs)
	{
		UserMsg *pTemp = sv_gpNewUserMsgs;
		sv_gpNewUserMsgs = sv_gpUserMsgs;
		SV_SendUserReg(&msg);
		sv_gpNewUserMsgs = pTemp;
	}
	host_client->hasusrmsgs = TRUE;

	// TODO: set userinfo to be sent?
	//host_client->sendinfo = true;

	// If the client was connected, tell the game dll to disconnect him/her.
	if ((host_client->active || host_client->spawned) && ent)
	{
		gEntityInterface.pfnClientDisconnect(ent);
	}

	Q_snprintf(szName, sizeof(szName), "%s", host_client->name);
	Q_snprintf(szAddress, sizeof(szAddress), "%s", NET_AdrToString(host_client->netchan.remote_address));
	Q_snprintf(szRejectReason, sizeof(szRejectReason), "Connection rejected by game\n");

	// Allow the game dll to reject this client.
	if (!gEntityInterface.pfnClientConnect(ent, szName, szAddress, szRejectReason))
	{
		// Reject the connection and drop the client.
#ifdef REHLDS_FIXES
		SV_ClientPrintf("%s\n", szRejectReason);
#else // REHLDS_FIXES
		MSG_WriteByte(&host_client->netchan.message, svc_stufftext);
		MSG_WriteString(&host_client->netchan.message, va("echo %s\n", szRejectReason));
#endif // REHLDS_FIXES
		SV_DropClient(host_client, FALSE, "Server refused connection because:  %s", szRejectReason);
		return;
	}

	MSG_WriteByte(&msg, svc_stufftext);
	MSG_WriteString(&msg, va("fullserverinfo \"%s\"\n", Info_Serverinfo()));
	for (i = 0, client = g_psvs.clients; i < g_psvs.maxclients; i++, client++)
	{
		if (client == host_client || client->active || client->connected || client->spawned)
			SV_FullClientUpdate(client, &msg);
	}
	Netchan_CreateFragments(TRUE, &host_client->netchan, &msg);
	Netchan_FragSend(&host_client->netchan);
	host_client->m_bSentNewResponse = TRUE;
}

void SV_SendRes_f(void)
{
	unsigned char data[NET_MAX_PAYLOAD];
	sizebuf_t msg;

	Q_memset(&msg, 0, sizeof(msg));
	msg.buffername = "SendResources";
	msg.data = data;
	msg.maxsize = sizeof(data);
	msg.cursize = 0;
	msg.flags = SIZEBUF_CHECK_OVERFLOW;

	if (cmd_source != src_command && (!host_client->spawned || host_client->active))
	{
		if (g_psvs.maxclients <= 1 || host_client->m_sendrescount <= 1)
		{
			host_client->m_sendrescount++;
			SV_SendResources(&msg);
			Netchan_CreateFragments(true, &host_client->netchan, &msg);
			Netchan_FragSend(&host_client->netchan);
		}
	}
}

void SV_Spawn_f(void)
{
	g_RehldsHookchains.m_SV_Spawn_f.callChain(SV_Spawn_f_internal);
}

void EXT_FUNC SV_Spawn_f_internal(void)
{
	unsigned char data[NET_MAX_PAYLOAD];
	sizebuf_t msg;

	Q_memset(&msg, 0, sizeof(msg));
	msg.buffername = "Spawning";
	msg.data = data;
	msg.maxsize = sizeof(data);
	msg.cursize = 0;
	msg.flags = SIZEBUF_CHECK_OVERFLOW;

	if (Cmd_Argc() != 3)
	{
		Con_Printf("spawn is not valid\n");
		return;
	}

#ifdef REHLDS_FIXES
	// Is already spawn
	if (host_client->spawned)
	{
		return;
	}
#endif // REHLDS_FIXES

	host_client->crcValue = Q_atoi(Cmd_Argv(2));

	COM_UnMunge2((unsigned char *)&host_client->crcValue, 4, (-1 - g_psvs.spawncount) & 0xFF);

	if (cmd_source == src_command)
	{
		Con_Printf("spawn is not valid from the console\n");
		return;
	}

	if (g_pcls.demoplayback || Q_atoi(Cmd_Argv(1)) == g_psvs.spawncount)
	{
#ifdef REHLDS_FIXES
		if (host_client->has_force_unmodified)
		{
			SV_DropClient(host_client, false, "You didn't send consistency response");
			return;
		}
#endif // REHLDS_FIXES

		// KTP: Sub-phase profiling for spawn handler (use global set in SV_Frame_Internal)
		bool ktp_spawn_prof = g_ktp_profiling_enabled;
		double ktp_t0 = 0.0, ktp_t1 = 0.0, ktp_t2 = 0.0, ktp_t3 = 0.0, ktp_t4 = 0.0, ktp_t5 = 0.0;
		bool ktp_is_hltv = (host_client->proxy != 0);

		if (ktp_spawn_prof) ktp_t0 = Sys_FloatTime();

		SZ_Write(&msg, g_psv.signon.data, g_psv.signon.cursize);

		if (ktp_spawn_prof) ktp_t1 = Sys_FloatTime();

		SV_WriteSpawn(&msg);

		if (ktp_spawn_prof) ktp_t2 = Sys_FloatTime();

#ifdef REHLDS_FIXES
		// Client was kicked in ClientPutInServer
		if (!host_client->connected)
			return;
#endif // REHLDS_FIXES

		SV_WriteVoiceCodec(&msg);

		if (ktp_spawn_prof) ktp_t3 = Sys_FloatTime();

		Netchan_CreateFragments(TRUE, &host_client->netchan, &msg);

		if (ktp_spawn_prof) ktp_t4 = Sys_FloatTime();

		Netchan_FragSend(&host_client->netchan);

		if (ktp_spawn_prof) ktp_t5 = Sys_FloatTime();

		// KTP: Log spawn sub-phases when total > 1ms
		if (ktp_spawn_prof)
		{
			double total_ms = (ktp_t5 - ktp_t0) * 1000.0;
			if (total_ms > 1.0)
			{
				double signon_ms  = (ktp_t1 - ktp_t0) * 1000.0;
				double wspawn_ms  = (ktp_t2 - ktp_t1) * 1000.0;
				double voice_ms   = (ktp_t3 - ktp_t2) * 1000.0;
				double frag_ms    = (ktp_t4 - ktp_t3) * 1000.0;
				double send_ms    = (ktp_t5 - ktp_t4) * 1000.0;

				Log_Printf("[KTP_SPAWN] client=%d(%s) hltv=%d total=%.3fms signon=%.3fms writespawn=%.3fms voice=%.3fms frag=%.3fms send=%.3fms sigonsize=%d\n",
					host_client - g_psvs.clients, host_client->name,
					ktp_is_hltv ? 1 : 0,
					total_ms, signon_ms, wspawn_ms, voice_ms, frag_ms, send_ms,
					g_psv.signon.cursize);
			}
		}
	}
	else
	{
#ifdef REHLDS_FIXES
		host_client->m_bSentNewResponse = FALSE;
#endif
		SV_New_f();
	}
}

void SV_CheckUpdateRate(double *rate)
{
	if (*rate == 0.0)
	{
		*rate = 0.05;
		return;
	}

	if (sv_maxupdaterate.value <= 0.001f && sv_maxupdaterate.value != 0.0f)
		Cvar_Set("sv_maxupdaterate", "30.0");
	if (sv_minupdaterate.value <= 0.001f && sv_minupdaterate.value != 0.0f)
		Cvar_Set("sv_minupdaterate", "1.0");

	if (sv_maxupdaterate.value != 0.0f)
	{
		if (*rate < 1.0 / sv_maxupdaterate.value)
			*rate = 1.0 / sv_maxupdaterate.value;
	}
	if (sv_minupdaterate.value != 0.0f)
	{
		if (*rate > 1.0 / sv_minupdaterate.value)
			*rate = 1.0 / sv_minupdaterate.value;
	}
}

void EXT_FUNC SV_RejectConnection(netadr_t *adr, char *fmt, ...)
{
	va_list argptr;
	char text[1024];
	va_start(argptr, fmt);
	Q_vsnprintf(text, sizeof(text), fmt, argptr);
	va_end(argptr);

	SZ_Clear(&net_message);
	MSG_WriteLong(&net_message, -1);
	MSG_WriteByte(&net_message, '9');
	MSG_WriteString(&net_message, text);
	NET_SendPacket(NS_SERVER, net_message.cursize, net_message.data, *adr);
	SZ_Clear(&net_message);
}

void SV_RejectConnectionForPassword(netadr_t *adr)
{
	SZ_Clear(&net_message);
	MSG_WriteLong(&net_message, -1);
	MSG_WriteByte(&net_message, '8');
	MSG_WriteString(&net_message, "BADPASSWORD");
	NET_SendPacket(NS_SERVER, net_message.cursize, net_message.data, *adr);
	SZ_Clear(&net_message);
}

int SV_GetFragmentSize(void *state)
{
	int size = FRAGMENT_S2C_MAX_SIZE;
	client_t *cl = (client_t *)state;

#ifdef REHLDS_FIXES
	if (cl->active && cl->spawned && cl->connected && cl->fully_connected && !sv_rehlds_force_dlmax.value)
#else // REHLDS_FIXES
	if (cl->active && cl->spawned && cl->connected && cl->fully_connected)
#endif // REHLDS_FIXES
	{
		size = FRAGMENT_S2C_MIN_SIZE;
		const char *val = Info_ValueForKey(cl->userinfo, "cl_dlmax");
		if (val[0] != 0)
		{
			size = Q_atoi( val );
			size = Q_clamp(size, FRAGMENT_S2C_MIN_SIZE, FRAGMENT_S2C_MAX_SIZE);
		}
	}

	return size;
}

qboolean EXT_FUNC SV_FilterUser(USERID_t *userid)
{
	int j = numuserfilters;
	for (int i = numuserfilters - 1; i >= 0; i--)
	{
		userfilter_t *filter = &userfilters[i];
		if (filter->banEndTime == 0.0f || filter->banEndTime > realtime)
		{
			if (SV_CompareUserID(userid, &filter->userid))
				return (qboolean)sv_filterban.value;
		}
		else
		{
			if (i + 1 < j)
				Q_memmove(filter, &filter[1], sizeof(userfilter_t) * (j - i + 1));

			numuserfilters = --j;
		}
	}

	return sv_filterban.value == 0.0f ? TRUE : FALSE;
}

int SV_CheckProtocol(netadr_t *adr, int nProtocol)
{
	return g_RehldsHookchains.m_SV_CheckProtocol.callChain(SV_CheckProtocol_internal, adr, nProtocol);
}

int EXT_FUNC SV_CheckProtocol_internal(netadr_t *adr, int nProtocol)
{
	if (adr == NULL)
	{
		Sys_Error("%s:  Null address\n", __func__);
	}

	if (nProtocol == PROTOCOL_VERSION)
	{
		return TRUE;
	}

	if (nProtocol < PROTOCOL_VERSION)
	{
		SV_RejectConnection(
			adr,
			"This server is using a newer protocol ( %i ) than your client ( %i ).  You should check for updates to your client.\n",
			PROTOCOL_VERSION,
			nProtocol);
	}
	else
	{
		char *contact = "(no email address specified)";
		if (sv_contact.string[0] != 0)
			contact = sv_contact.string;

		SV_RejectConnection(
			adr,
			"This server is using an older protocol ( %i ) than your client ( %i ).  If you believe this server is outdated, you can contact the server administrator at %s.\n",
			PROTOCOL_VERSION,
			nProtocol,
			contact);
	}

	return FALSE;
}

typedef struct challenge_s
{
	netadr_t adr;
	int challenge;
	int time;
} challenge_t;

challenge_t g_rg_sv_challenges[MAX_CHALLENGES];
#ifdef REHLDS_OPT_PEDANTIC
int g_oldest_challenge = 0;
#endif

typedef struct challenge_buf_s
{
	uint32_t ip;
	uint32_t salt[15];
} challenge_buf_t;

challenge_buf_t g_raw_challenge_buf;

void SV_ChallengesInit()
{
#ifdef REHLDS_FIXES
	static_assert(sizeof(g_raw_challenge_buf) == 64u, "Invalid g_raw_challenge_buf size");
	for (uint32_t& s : g_raw_challenge_buf.salt)
		s = __rdtsc() * rand();
#endif
}

bool EXT_FUNC SV_CheckChallenge_api(const netadr_t &adr, int nChallengeValue) {
	if (NET_IsLocalAddress(adr))
		return TRUE;

#ifdef REHLDS_FIXES
	return SV_GetChallenge(adr) == nChallengeValue;
#else
	for (int i = 0; i < MAX_CHALLENGES; i++) {
		if (NET_CompareBaseAdr(adr, g_rg_sv_challenges[i].adr))
			return nChallengeValue == g_rg_sv_challenges[i].challenge;
	}

	return FALSE;
#endif
}

int SV_CheckChallenge(netadr_t *adr, int nChallengeValue)
{
	if (!adr)
		Sys_Error("%s:  Null address\n", __func__);

	if (NET_IsLocalAddress(*adr))
		return TRUE;

#ifdef REHLDS_FIXES
	if (SV_GetChallenge(*adr) == nChallengeValue)
		return TRUE;
#else
	for (int i = 0; i < MAX_CHALLENGES; i++)
	{
		if (NET_CompareBaseAdr(net_from, g_rg_sv_challenges[i].adr))
		{
			if (nChallengeValue != g_rg_sv_challenges[i].challenge)
			{
				SV_RejectConnection(adr, "Bad challenge.\n");
				return FALSE;
			}
			return TRUE;
		}
	}
#endif
	SV_RejectConnection(adr, "No challenge for your address.\n");
	return FALSE;
}

int SV_CheckIPRestrictions(netadr_t *adr, int nAuthProtocol)
{
	return g_RehldsHookchains.m_SV_CheckIPRestrictions.callChain(SV_CheckIPRestrictions_internal, adr, nAuthProtocol);
}

int EXT_FUNC SV_CheckIPRestrictions_internal(netadr_t *adr, int nAuthProtocol)
{
	if (sv_lan.value || nAuthProtocol != 3)
	{
		if (nAuthProtocol == 2)
			return 1;

		return (sv_lan.value && (NET_CompareClassBAdr(*adr, net_local_adr) || NET_IsReservedAdr(*adr)));
	}
	return 1;
}

int SV_CheckIPConnectionReuse(netadr_t *adr)
{
	int count = 0;

	client_t *cl = g_psvs.clients;
	for (int i = 0; i < g_psvs.maxclients; i++, cl++)
	{
		if (cl->connected && !cl->fully_connected && NET_CompareBaseAdr(cl->netchan.remote_address, *adr))
		{
			count++;
		}
	}

#ifdef REHLDS_FIXES
	if (count > (int)sv_rehlds_maxclients_from_single_ip.value)
	{
		Log_Printf("Too many connect packets from %s (%i>%i)\n", NET_AdrToString(*adr), count, (int)sv_rehlds_maxclients_from_single_ip.value);
		SV_RejectConnection(adr, "Too many connect packets from your ip address\n");
		return 0;
	}
#else
	if (count > 5)
	{
		Log_Printf("Too many connect packets from %s\n", NET_AdrToString(*adr));
		return 0;
	}
#endif

	return 1;
}

int SV_FinishCertificateCheck(netadr_t *adr, int nAuthProtocol, char *szRawCertificate, char *userinfo)
{
	return g_RehldsHookchains.m_SV_FinishCertificateCheck.callChain(SV_FinishCertificateCheck_internal, adr, nAuthProtocol, szRawCertificate, userinfo);
}

int EXT_FUNC SV_FinishCertificateCheck_internal(netadr_t *adr, int nAuthProtocol, char *szRawCertificate, char *userinfo)
{
	if (nAuthProtocol != 2)
	{
		if (Q_stricmp(szRawCertificate, "steam"))
		{
			SV_RejectConnection(adr, "Expecting STEAM authentication USERID ticket!\n");
			return 0;
		}

		return 1;
	}

	if (Q_strlen(szRawCertificate) != 32)
	{
		SV_RejectConnection(adr, "Invalid CD Key.\n");
		return 0;
	}

	if (adr->type == NA_LOOPBACK)
	{
		return 1;
	}

	const char *val = Info_ValueForKey(userinfo, "*hltv");

	if (val[0] == 0 || Q_atoi(val) != TYPE_PROXY)
	{
		SV_RejectConnection(adr, "Invalid CD Key.\n");
		return 0;
	}

	return 1;
}

int SV_CheckKeyInfo(netadr_t *adr, char *protinfo, unsigned short *port, int *pAuthProtocol, char *pszRaw, char *cdkey)
{
	return g_RehldsHookchains.m_SV_CheckKeyInfo.callChain(SV_CheckKeyInfo_internal, adr, protinfo, port, pAuthProtocol, pszRaw, cdkey);
}

int EXT_FUNC SV_CheckKeyInfo_internal(netadr_t *adr, char *protinfo, unsigned short *port, int *pAuthProtocol, char *pszRaw, char *cdkey)
{
	const char *s = Info_ValueForKey(protinfo, "prot");
	int nAuthProtocol = Q_atoi(s);

	if (nAuthProtocol <= 0 || nAuthProtocol > 4)
	{
		SV_RejectConnection(adr, "Invalid connection.\n");
		return 0;
	}

	s = Info_ValueForKey(protinfo, "raw");

	if (s[0] == '\0' || (nAuthProtocol == 2 && Q_strlen(s) != 32))
	{
		SV_RejectConnection(adr, "Invalid authentication certificate length.\n");
		return 0;
	}

	Q_strcpy(pszRaw, s);

	if (nAuthProtocol != 2)
	{
		s = Info_ValueForKey(protinfo, "cdkey");

		if (Q_strlen(s) != 32)
		{
			SV_RejectConnection(adr, "Invalid hashed CD key.\n");
			return 0;
		}
	}

	Q_snprintf(cdkey, 64, "%s", s);
	*pAuthProtocol = nAuthProtocol;
	*port = Q_atoi("27005");

	return 1;
}

int SV_CheckForDuplicateSteamID(client_t *client)
{
	if (sv_lan.value != 0.0f)
		return -1;

	for (int i = 0; i < g_psvs.maxclients; i++)
	{
		client_t *cl = &g_psvs.clients[i];

		if (!cl->connected || cl->fakeclient || cl == client)
			continue;

		if (cl->network_userid.idtype != AUTH_IDTYPE_STEAM && cl->network_userid.idtype != AUTH_IDTYPE_VALVE)
			continue;

		if (SV_CompareUserID(&client->network_userid, &cl->network_userid))
			return i;
	}

	return -1;
}

qboolean SV_CheckForDuplicateNames(char *userinfo, qboolean bIsReconnecting, int nExcludeSlot)
{
	int dupc = 0;
	qboolean changed = FALSE;

	const char *val = Info_ValueForKey(userinfo, "name");

#ifndef REHLDS_FIXES
 	if (!val || val[0] == '\0' || Q_strstr(val, "..") != NULL || Q_strstr(val, "\"") != NULL || Q_strstr(val, "\\") != NULL)
	{
		Info_SetValueForKey(userinfo, "name", "unnamed", MAX_INFO_STRING);
		return TRUE;
	}
#endif // REHLDS_FIXES

	char rawname[MAX_NAME];
	Q_strncpy(rawname, val, MAX_NAME - 1);

	while (true)
	{
		int clientId = 0;
		client_t *client = &g_psvs.clients[0];
		for (; clientId < g_psvs.maxclients; clientId++, client++)
		{
			if (client->connected && !(clientId == nExcludeSlot && bIsReconnecting) && !Q_stricmp(client->name, val))
				break;
		}

		// no duplicates for current name
		if (clientId == g_psvs.maxclients)
			return changed;

		char newname[MAX_NAME];
		const int maxLenDupName = MAX_NAME - (sizeof("(d)") - 1);

		Q_snprintf(newname, sizeof(newname), "(%d)%.*s", ++dupc, maxLenDupName - 1, rawname);

#ifdef REHLDS_FIXES
		// Fix possibly incorrectly cut UTF8 chars
		if (!Q_UnicodeValidate(newname))
		{
			Q_UnicodeRepair(newname);
		}
#endif // REHLDS_FIXES

		Info_SetValueForKey(userinfo, "name", newname, MAX_INFO_STRING);
		val = Info_ValueForKey(userinfo, "name");
		changed = TRUE;
	}
}

#ifdef REHLDS_FIXES
void SV_ReplaceSpecialCharactersInName(char *newname, const char *oldname)
{
	size_t remainChars = MAX_NAME - 1;
	size_t n = 0;
	for (const char *s = oldname; *s != '\0' && remainChars; s++)
	{
		if (*s == '#' ||
			*s == '%' ||
			*s == '&' ||
			(n && newname[n-1] == '+' && (signed char)*s > 0 && isalnum(*s)))
		{
			if (remainChars < 3)
				break;

			// http://unicode-table.com/blocks/halfwidth-and-fullwidth-forms/
			newname[n++] = char(0xEF);
			newname[n++] = 0xBC | (((*s - 0x20) & 0x40) >> 6);
			newname[n++] = 0x80 + ((*s - 0x20) & 0x3F);

			remainChars -= 3;
		}
		else
		{
			newname[n++] = *s;
			remainChars--;
		}
	}
	newname[n] = '\0';
}
#endif

int SV_CheckUserInfo(netadr_t *adr, char *userinfo, qboolean bIsReconnecting, int nReconnectSlot, char *name)
{
	return g_RehldsHookchains.m_SV_CheckUserInfo.callChain(SV_CheckUserInfo_internal, adr, userinfo, bIsReconnecting, nReconnectSlot, name);
}

int EXT_FUNC SV_CheckUserInfo_internal(netadr_t *adr, char *userinfo, qboolean bIsReconnecting, int nReconnectSlot, char *name)
{
	const char *s;
	char newname[MAX_NAME];
	int proxies;

	if (!NET_IsLocalAddress(*adr))
	{
		const char* password = Info_ValueForKey(userinfo, "password");

		if (sv_password.string[0] != '\0' && Q_stricmp(sv_password.string, "none") && Q_strcmp(sv_password.string, password))
		{
#ifdef REHLDS_FIXES
			if (password[0] == '\0')
			{
				Con_Printf("%s:  connect without password\n", NET_AdrToString(*adr));
				SV_RejectConnection(adr, "No password set. Clean your userinfo.\n");
			}
			else
#endif // REHLDS_FIXES
			{
				Con_Printf("%s:  password failed\n", NET_AdrToString(*adr));
				SV_RejectConnectionForPassword(adr);
			}

			return 0;
		}
	}

#ifndef REHLDS_FIXES
	int i = Q_strlen(userinfo);
	if (i <= 4 || Q_strstr(userinfo, "\\\\") || userinfo[i - 1] == '\\')
	{
		SV_RejectConnection(adr, "Unknown HLTV client type.\n");

		return 0;
	}
#endif

	Info_RemoveKey(userinfo, "password");

	s = Info_ValueForKey(userinfo, "name");
#ifdef REHLDS_FIXES
	SV_ReplaceSpecialCharactersInName(newname, s);
#else // REHLDS_FIXES
	Q_strncpy(newname, s, sizeof(newname) - 1);
	newname[sizeof(newname) - 1] = '\0';

	for (char* pChar = newname; *pChar; pChar++)
	{
		if (*pChar == '%'
			|| *pChar == '&'
			)
			*pChar = ' ';
	}
#endif // REHLDS_FIXES

#ifdef REHLDS_FIXES
	Q_strcpy(name, newname);
	Q_StripUnprintableAndSpace(name);
#else // REHLDS_FIXES
	TrimSpace(newname, name);
#endif // REHLDS_FIXES

	if (!Q_UnicodeValidate(name))
	{
		Q_UnicodeRepair(name);
	}

#ifndef REHLDS_FIXES
	for (char* pChar = newname; *pChar == '#'; pChar++)
	{
		*pChar = ' ';
	}
#endif

	if (name[0] == '\0' || !Q_stricmp(name, "console") || Q_strstr(name, "..") != NULL)
	{
		Info_SetValueForKey(userinfo, "name", "unnamed", MAX_INFO_STRING);
	}
	else
	{
		Info_SetValueForKey(userinfo, "name", name, MAX_INFO_STRING);
	}

	if (SV_CheckForDuplicateNames(userinfo, bIsReconnecting, nReconnectSlot))
	{
		Q_strncpy(name, Info_ValueForKey(userinfo, "name"), MAX_NAME - 1);
		name[MAX_NAME - 1] = '\0';
	}

	s = Info_ValueForKey(userinfo, "*hltv");
	if (!s[0])
		return 1;

	switch (Q_atoi(s))
	{
	case TYPE_CLIENT:
		return 1;

	case TYPE_PROXY:
		SV_CountProxies(&proxies);
		if (proxies >= sv_proxies.value && !bIsReconnecting)
		{
			SV_RejectConnection(adr, "Proxy slots are full.\n");
			return 0;
		}
		return 1;

	case TYPE_COMMENTATOR:
		SV_RejectConnection(adr, "Please connect to HLTV master proxy.\n");
		return 0;

	default:
		SV_RejectConnection(adr, "Unknown HLTV client type.\n");
		return 0;
	}
}

int SV_FindEmptySlot(netadr_t *adr, int *pslot, client_t ** ppClient)
{
	if (g_psvs.maxclients > 0)
	{
		int slot;
		client_t *client = g_psvs.clients;

		for (slot = 0; slot < g_psvs.maxclients; slot++, client++)
		{
			if (!client->active && !client->spawned && !client->connected)
				break;
		}

		if (slot < g_psvs.maxclients)
		{
			*pslot = slot;
			*ppClient = client;
			return 1;
		}
	}

	SV_RejectConnection(adr, "Server is full.\n");
	return 0;
}

void SV_ConnectClient(void)
{
	g_RehldsHookchains.m_SV_ConnectClient.callChain(SV_ConnectClient_internal);
}

void EXT_FUNC SV_ConnectClient_internal(void)
{
	client_t *client;
	netadr_t adr;
	int nClientSlot = 0;
#ifdef REHLDS_FIXES
	char userinfo[MAX_INFO_STRING];
#else
	char userinfo[1024];
#endif
	char protinfo[1024];
	char cdkey[64] = {};
	const char *s;
	char name[32];
	char szRawCertificate[512];
	int nAuthProtocol;
	unsigned short port;
	qboolean reconnect;
	qboolean bIsSecure;

	client = NULL;
	Q_memcpy(&adr, &net_from, sizeof(adr));
	nAuthProtocol = -1;
	reconnect = FALSE;
	port = Q_atoi("27005");
	if (Cmd_Argc() < 5)
	{
		SV_RejectConnection(&adr, "Insufficient connection info\n");
		return;
	}

	if (!SV_CheckProtocol(&adr, Q_atoi(Cmd_Argv(1))))
		return;

	if (!SV_CheckChallenge(&adr, Q_atoi(Cmd_Argv(2))))
		return;

	Q_memset(szRawCertificate, 0, sizeof(szRawCertificate));
	s = Cmd_Argv(3);
	if (!Info_IsValid(s))
	{
		SV_RejectConnection(&adr, "Invalid protinfo in connect command\n");
		return;
	}

	Q_strncpy(protinfo, s, sizeof(protinfo) - 1);
	protinfo[sizeof(protinfo) - 1] = 0;
	if (!SV_CheckKeyInfo(&adr, protinfo, &port, &nAuthProtocol, szRawCertificate, cdkey))
		return;

	if (!SV_CheckIPRestrictions(&adr, nAuthProtocol))
	{
		SV_RejectConnection(&adr, "LAN servers are restricted to local clients (class C).\n");
		return;
	}

	s = Cmd_Argv(4);
#ifdef REHLDS_FIXES
	// truncate to 255 before sanity checks
	if (Q_strlen(s) > MAX_INFO_STRING - 1 || !Info_IsValid(s))
#else
	if (Q_strlen(s) > 256 || !Info_IsValid(s))
#endif
	{
		SV_RejectConnection(&adr, "Invalid userinfo in connect command\n");
		return;
	}
	Q_strncpy(userinfo, s, sizeof(userinfo) - 1);
	userinfo[sizeof(userinfo) - 1] = 0;
	if (Master_IsLanGame() || nAuthProtocol == 2 || nAuthProtocol == 3)
	{
		for (nClientSlot = 0; nClientSlot < g_psvs.maxclients; nClientSlot++)
		{
			client = &g_psvs.clients[nClientSlot];
#ifndef REHLDS_FIXES
			if (NET_CompareAdr(adr, client->netchan.remote_address))
			{
				reconnect = TRUE;
				break;
			}
#else // REHLDS_FIXES
			auto isTimedOut = [](client_t* cl)
			{
				return realtime - cl->netchan.last_received > 10.0;
			};

			if (NET_CompareBaseAdr(adr, client->netchan.remote_address) && (adr.port == client->netchan.remote_address.port || isTimedOut(client))) {
				reconnect = TRUE;
				break;
			}
#endif // REHLDS_FIXES
		}
	}

	if (!SV_CheckUserInfo(&adr, userinfo, reconnect, nClientSlot, name))
		return;

	if (!SV_FinishCertificateCheck(&adr, nAuthProtocol, szRawCertificate, userinfo))
		return;

	if (reconnect)
	{
#ifndef REHLDS_FIXES
		Steam_NotifyClientDisconnect(client);
#endif

		if ((client->active || client->spawned) && client->edict)
			gEntityInterface.pfnClientDisconnect(client->edict);

#ifdef REHLDS_FIXES
		// FIXED: Call after pfnClientDisconnect
		// because 3rd-party may expects that useful data (eg steamid) hasn't reset yet
		Steam_NotifyClientDisconnect(client);
#endif

		Con_Printf("%s:reconnect\n", NET_AdrToString(adr));
	}
	else
	{
		if (!SV_FindEmptySlot(&adr, &nClientSlot, &client))
			return;
	}

	if (!SV_CheckIPConnectionReuse(&adr))
		return;

	host_client = client;
	client->userid = g_userid++;
	if (nAuthProtocol == 3)
	{
		char szSteamAuthBuf[1024];
		int len = net_message.cursize - msg_readcount;
		if (net_message.cursize - msg_readcount <= 0 || len >= sizeof(szSteamAuthBuf))
		{
			SV_RejectConnection(&adr, "STEAM certificate length error! %i/%i\n", net_message.cursize - msg_readcount, sizeof(szSteamAuthBuf));
			return;
		}
		Q_memcpy(szSteamAuthBuf, &net_message.data[msg_readcount], len);
		client->network_userid.clientip = *(uint32 *)&adr.ip[0];
		if (adr.type == NA_LOOPBACK)
		{
			if (sv_lan.value <= 0.0f)
				client->network_userid.clientip = *(uint32 *)&adr.ip[0];
			else
				client->network_userid.clientip = 0x7F000001; //127.0.0.1
		}

		client->netchan.remote_address.port = adr.port ? adr.port : port;
		if (!Steam_NotifyClientConnect(client, szSteamAuthBuf, len))
		{
			if (sv_lan.value == 0.0f)
			{
				SV_RejectConnection(&adr, "STEAM validation rejected\n");
				return;
			}
			host_client->network_userid.idtype = AUTH_IDTYPE_STEAM;
			host_client->network_userid.m_SteamID = 0;
		}
	}
	else
	{
		if (nAuthProtocol != 2)
		{
			SV_RejectConnection(&adr, "Invalid authentication type\n");
			return;
		}

		const char* val = Info_ValueForKey(userinfo, "*hltv");
		if (!Q_strlen(val))
		{
			SV_RejectConnection(&adr, "Invalid validation type\n");
			return;
		}
		if (Q_atoi(val) != TYPE_PROXY)
		{
			SV_RejectConnection(&adr, "Invalid validation type\n");
			return;
		}
		host_client->network_userid.idtype = AUTH_IDTYPE_LOCAL;
		host_client->network_userid.m_SteamID = 0;
		host_client->network_userid.clientip = *(uint32 *)&adr.ip[0];
		Steam_NotifyBotConnect(client);
	}

	SV_ClearResourceLists(host_client);
	SV_ClearFrames(&host_client->frames);

	host_client->frames = (client_frame_t *)Mem_ZeroMalloc(sizeof(client_frame_t) * SV_UPDATE_BACKUP);
	host_client->resourcesneeded.pPrev = &host_client->resourcesneeded;
	host_client->resourcesneeded.pNext = &host_client->resourcesneeded;
	host_client->resourcesonhand.pPrev = &host_client->resourcesonhand;
	host_client->resourcesonhand.pNext = &host_client->resourcesonhand;
	host_client->edict = EDICT_NUM(nClientSlot + 1);

	if (g_modfuncs.m_pfnConnectClient)
		g_modfuncs.m_pfnConnectClient(nClientSlot);

	Netchan_Setup(NS_SERVER, &host_client->netchan, adr, client - g_psvs.clients, client, SV_GetFragmentSize);
	host_client->next_messageinterval = 5.0;
	host_client->next_messagetime = realtime + 0.05;
	host_client->delta_sequence = -1;
	Q_memset(&host_client->lastcmd, 0, sizeof(usercmd_t));
	host_client->nextping = -1.0;
	if (host_client->netchan.remote_address.type == NA_LOOPBACK)
	{
		Con_DPrintf("Local connection.\n");
	}
	else
	{
		Con_DPrintf("Client %s connected\nAdr: %s\n", name, NET_AdrToString(host_client->netchan.remote_address));
	}
#ifndef REHLDS_OPT_PEDANTIC
	Q_strncpy(host_client->hashedcdkey, cdkey, 32);
	host_client->hashedcdkey[32] = '\0';
#else
	MD5Context_t ctx;
	MD5Init(&ctx);
	MD5Update(&ctx, (unsigned char *)cdkey, sizeof(cdkey));
	MD5Final((unsigned char *)host_client->hashedcdkey, &ctx);
#endif

	host_client->active = FALSE;
	host_client->spawned = FALSE;
	host_client->connected = TRUE;
	host_client->uploading = FALSE;
	host_client->fully_connected = FALSE;
	// KTP: here and not SV_New_f, which re-runs on every map of the same connection.
	KTP_NetSessionBegin(host_client - g_psvs.clients, realtime);
	KTP_NetClientBegin(host_client - g_psvs.clients, realtime);
	KTP_NetSendForget(host_client - g_psvs.clients);

#ifdef REHLDS_FIXES
	host_client->m_bSentNewResponse = FALSE;
	g_GameClients[host_client - g_psvs.clients]->SetSpawnedOnce(false);
#endif // REHLDS_FIXES

	bIsSecure = Steam_GSBSecure();
	Netchan_OutOfBandPrint(NS_SERVER, adr, "%c %i \"%s\" %i %i", S2C_CONNECTION, host_client->userid, NET_AdrToString(host_client->netchan.remote_address), bIsSecure, build_number()
#ifdef REHLDS_FIXES
		+ 5970 // Send a fake build number greater than 5970 because the client checks for an older server build into CL_Move
#endif
	);

	Log_Printf("\"%s<%i><%s><>\" connected, address \"%s\"\n", name, host_client->userid, SV_GetClientIDString(host_client), NET_AdrToString(host_client->netchan.remote_address));
#ifdef REHLDS_FIXES
	Q_strncpy(host_client->userinfo, userinfo, MAX_INFO_STRING - 1);
#else
	Q_strncpy(host_client->userinfo, userinfo, MAX_INFO_STRING);
#endif
	host_client->userinfo[MAX_INFO_STRING - 1] = 0;

	SV_ExtractFromUserinfo(host_client);
	Info_SetValueForStarKey(host_client->userinfo, "*sid", va("%lld", host_client->network_userid.m_SteamID), MAX_INFO_STRING);

	host_client->datagram.flags = SIZEBUF_ALLOW_OVERFLOW;
	host_client->datagram.data = (byte *)host_client->datagram_buf;
	host_client->datagram.maxsize = sizeof(host_client->datagram_buf);
	host_client->datagram.buffername = host_client->name;
	host_client->sendinfo_time = 0.0f;

	//Rehlds Security
	Rehlds_Security_ClientConnected(host_client - g_psvs.clients);

	g_RehldsHookchains.m_ClientConnected.callChain(NULL, GetRehldsApiClient(host_client));
}

void SVC_Ping(void)
{
	char data[6] = "\xff\xff\xff\xffj";
	NET_SendPacket(NS_SERVER, sizeof(data), data, net_from);
}

int EXT_FUNC SV_GetChallenge(const netadr_t& adr)
{
#ifdef REHLDS_FIXES
	uint8_t digest[16];
	g_raw_challenge_buf.ip = *(uint32_t*)adr.ip;
	MD5Context_t ctx;
	MD5Init(&ctx);
	MD5Update(&ctx, (uint8_t *)&g_raw_challenge_buf, sizeof(g_raw_challenge_buf));
	MD5Final(digest, &ctx);
	return *(int *)digest & 0x7FFFFFFF;
#else
	int i;
#ifndef REHLDS_OPT_PEDANTIC
	int oldest = 0;
	int oldestTime = INT_MAX;
#endif

	for (i = 0; i < MAX_CHALLENGES; i++)
	{
		if (NET_CompareBaseAdr(adr, g_rg_sv_challenges[i].adr))
			break;
#ifndef REHLDS_OPT_PEDANTIC
		if (g_rg_sv_challenges[i].time < oldestTime)
		{
			oldest = i;
			oldestTime = g_rg_sv_challenges[i].time;
		}
#endif
	}

	if (i == MAX_CHALLENGES)
	{
#ifdef REHLDS_OPT_PEDANTIC
		// oldest challenge is always next after last generated
		i = g_oldest_challenge++;

		if (g_oldest_challenge >= MAX_CHALLENGES)
			g_oldest_challenge = 0;
#else
		i = oldest;
#endif
		// generate new challenge number
#ifdef REHLDS_FIXES
		g_rg_sv_challenges[i].challenge = (RandomLong(0, 0x7fff) << 16) | (RandomLong(0, 0xffff));
#else // REHLDS_FIXES
		g_rg_sv_challenges[i].challenge = (RandomLong(0, 36863) << 16) | (RandomLong(0, 65535));
#endif // REHLDS_FIXES
		g_rg_sv_challenges[i].adr = adr;
		g_rg_sv_challenges[i].time = (int)realtime;
	}

	return g_rg_sv_challenges[i].challenge;
#endif
}

void SVC_GetChallenge(void)
{
#ifdef REHLDS_FIXES
	if (!g_psv.active)
		return;
#endif

	char data[1024];
	qboolean steam = (Cmd_Argc() == 2 && !Q_stricmp(Cmd_Argv(1), "steam"));
	int challenge = SV_GetChallenge(net_from);

	if (steam)
		Q_snprintf(data, sizeof(data), "\xFF\xFF\xFF\xFF%c00000000 %u 3 %lld %d\n", S2C_CHALLENGE, challenge, g_RehldsHookchains.m_Steam_GSGetSteamID.callChain(Steam_GSGetSteamID), Steam_GSBSecure());
	else
	{
		Con_DPrintf("Server requiring authentication\n");
		Q_snprintf(data, sizeof(data), "\xFF\xFF\xFF\xFF%c00000000 %u 2\n", S2C_CHALLENGE, challenge);
	}

	// Give 3-rd party plugins a chance to modify challenge response
	g_RehldsHookchains.m_SVC_GetChallenge_mod.callChain(NULL, data, challenge);
	NET_SendPacket(NS_SERVER, Q_strlen(data) + 1, data, net_from);
}

void SVC_ServiceChallenge(void)
{
	char data[128];
	const char *type;
	int challenge;

	if (Cmd_Argc() != 2)
		return;

	type = Cmd_Argv(1);
	if (!type)
		return;

	if (!type[0] || Q_stricmp(type, "rcon"))
		return;

	challenge = SV_GetChallenge(net_from);

	Q_snprintf(data, sizeof(data), "%c%c%c%cchallenge %s %u\n", 255, 255, 255, 255, type, challenge);

	NET_SendPacket(NS_SERVER, Q_strlen(data) + 1, data, net_from);
}

void SV_ResetModInfo(void)
{
	FileHandle_t hLibListFile;
	unsigned int nFileSize;
	char *pszInputStream;
	int nBytesRead;
	char *pStreamPos;
	char szDllListFile[260];
	char szValue[256];
	char szKey[64];

	Q_memset(&gmodinfo, 0, sizeof(modinfo_t));
	gmodinfo.version = 1;
	gmodinfo.svonly = TRUE;
	gmodinfo.num_edicts = NUM_EDICTS;

	Q_snprintf(szDllListFile, sizeof(szDllListFile), "%s", "liblist.gam");
	hLibListFile = FS_Open(szDllListFile, "rb");
	if (!hLibListFile)
		return;

	nFileSize = FS_Size(hLibListFile);
	if (!nFileSize || (signed int)nFileSize > 256 * 1024)
	{
		Sys_Error("%s: Game listing file size is bogus [%s: size %i]", __func__, "liblist.gam", nFileSize);
	}

	pszInputStream = (char *)Mem_Malloc(nFileSize + 1);
	if (!pszInputStream)
	{
		Sys_Error("%s: Could not allocate space for game listing file of %i bytes", __func__, nFileSize + 1);
	}

	nBytesRead = FS_Read(pszInputStream, nFileSize, 1, hLibListFile);
	if (nBytesRead != nFileSize)
	{
		Sys_Error("%s: Error reading in game listing file, expected %i bytes, read %i", __func__, nFileSize, nBytesRead);
	}

	pszInputStream[nFileSize] = 0;
	pStreamPos = pszInputStream;
	com_ignorecolons = TRUE;
	while (1)
	{
		pStreamPos = COM_Parse(pStreamPos);
		if (com_token[0] == 0)
			break;
		Q_strncpy(szKey, com_token, sizeof(szKey) - 1);
		szKey[sizeof(szKey) - 1] = 0;
		pStreamPos = COM_Parse(pStreamPos);
		Q_strncpy(szValue, com_token, sizeof(szValue) - 1);
		szValue[sizeof(szValue) - 1] = 0;

		if (Q_stricmp(szKey, "gamedll"))
			DLL_SetModKey(&gmodinfo, szKey, szValue);
	}

	com_ignorecolons = FALSE;
	Mem_Free(pszInputStream);
	FS_Close(hLibListFile);
}

int SV_GetFakeClientCount(void)
{
	int i;
	int fakeclients = 0;

	for (i = 0; i < g_psvs.maxclients; i++)
	{
		client_t *client = &g_psvs.clients[i];

		if (client->fakeclient)
			fakeclients++;
	}
	return fakeclients;
}

NOXREF qboolean SV_GetModInfo(char *pszInfo, char *pszDL, int *version, int *size, qboolean *svonly, qboolean *cldll, char *pszHLVersion)
{
	NOXREFCHECK;
	if (gmodinfo.bIsMod)
	{
		Q_strcpy(pszInfo, gmodinfo.szInfo);
		Q_strcpy(pszDL, gmodinfo.szDL);
		Q_strcpy(pszHLVersion, gmodinfo.szHLVersion);

		*version = gmodinfo.version;
		*size = gmodinfo.size;
		*svonly = gmodinfo.svonly;
		*cldll = gmodinfo.cldll;
	}
	else
	{
		Q_strcpy(pszInfo, "");
		Q_strcpy(pszDL, "");
		Q_strcpy(pszHLVersion, "");

		*version = 1;
		*size = 0;
		*svonly = TRUE;
		*cldll = FALSE;
	}
	return gmodinfo.bIsMod;
}

NOXREF qboolean RequireValidChallenge(netadr_t* /*adr*/)
{
	NOXREFCHECK;
	return sv_enableoldqueries.value == 0.0f;
}

NOXREF qboolean ValidInfoChallenge(netadr_t *adr, const char *nugget)
{
	NOXREFCHECK;
	if (nugget && g_psv.active && g_psvs.maxclients > 1)
	{
		if (RequireValidChallenge(adr))
			return Q_stricmp(nugget, "Source Engine Query") == 0;
		return TRUE;
	}
	return FALSE;
}

NOXREF int GetChallengeNr(netadr_t *adr)
{
	NOXREFCHECK;
	int oldest = 0;
	int oldestTime = 0x7FFFFFFFu;
	int i;

	for (i = 0; i < MAX_CHALLENGES; i++)
	{
		if (NET_CompareBaseAdr(*adr, g_rg_sv_challenges[i].adr))
			break;

		if (g_rg_sv_challenges[i].time < oldestTime)
		{
			oldestTime = g_rg_sv_challenges[i].time;
			oldest = i;
		}
	}
	if (i == MAX_CHALLENGES)
	{
		g_rg_sv_challenges[oldest].challenge = RandomLong(0, 65535) | (RandomLong(0, 36863) << 16);
		g_rg_sv_challenges[oldest].adr = net_from;
		g_rg_sv_challenges[oldest].time = realtime;
		i = oldest;
	}
	return g_rg_sv_challenges[i].challenge;
}

NOXREF qboolean CheckChallengeNr(netadr_t *adr, int nChallengeValue)
{
	NOXREFCHECK;
	int i;
	if (nChallengeValue == -1 || adr == NULL)
		return FALSE;

	for (i = 0; i < MAX_CHALLENGES; i++)
	{
		if (NET_CompareBaseAdr(*adr, g_rg_sv_challenges[i].adr))
		{
			if (g_rg_sv_challenges[i].challenge == nChallengeValue)
			{
				if (g_rg_sv_challenges[i].time + 3600.0f >= realtime)
					return TRUE;
			}
			return FALSE;
		}
	}
	return FALSE;
}

NOXREF void ReplyServerChallenge(netadr_t *adr)
{
	NOXREFCHECK;
	char buffer[16];
	sizebuf_t buf;

	buf.buffername = "SVC_Challenge";
	buf.data = (byte *)buffer;
	buf.maxsize = sizeof(buffer);
	buf.cursize = 0;
	buf.flags = SIZEBUF_ALLOW_OVERFLOW;

	MSG_WriteLong(&buf, 0xffffffff);
	MSG_WriteByte(&buf, S2C_CHALLENGE);
	MSG_WriteLong(&buf, GetChallengeNr(adr));
	NET_SendPacket(NS_SERVER, buf.cursize, (char *)buf.data, *adr);
}

NOXREF qboolean ValidChallenge(netadr_t *adr, int challengeNr)
{
	NOXREFCHECK;
	if (!g_psv.active)
		return FALSE;

	if (g_psvs.maxclients <= 1)
		return FALSE;

	if (!RequireValidChallenge(adr) || CheckChallengeNr(adr, challengeNr))
		return TRUE;

	ReplyServerChallenge(adr);
	return FALSE;
}

NOXREF void SVC_InfoString(void)
{
	NOXREFCHECK;
	int i;
	int count = 0;
	int proxy = 0;
	sizebuf_t buf;
	unsigned char data[MAX_ROUTEABLE_PACKET];
	char address[256];
	char gd[260];
	char info[2048];
	int iHasPW = 0;
	char szOS[2];

#ifdef _WIN32
	if (noip && noipx)
		return;
#else
	if (noip)
		return;
#endif // _WIN32

	if (!g_psv.active)
		return;

	buf.buffername = "SVC_InfoString";
	buf.data = data;
	buf.maxsize = sizeof(data);
	buf.cursize = 0;
	buf.flags = SIZEBUF_ALLOW_OVERFLOW;

	for (i = 0; i < g_psvs.maxclients; i++)
	{
		client_t *client = &g_psvs.clients[i];
		if (client->active || client->spawned || client->connected)
		{
			if (client->proxy)
				proxy++;
			else
				count++;
		}
	}

	address[0] = 0;

#ifdef _WIN32
	if (noip && !noipx)
		Q_strncpy(address, NET_AdrToString(net_local_ipx_adr), 255);
	else
		Q_strncpy(address, NET_AdrToString(net_local_adr), 255);

	Q_strcpy(szOS, "w");
#else
	Q_strncpy(address, NET_AdrToString(net_local_adr), 255);
	Q_strcpy(szOS, "l");

#endif // _WIN32

	address[255] = 0;

	info[0] = 0;

	if (*sv_password.string)
		iHasPW = Q_stricmp(sv_password.string, "none") != 0;

	Info_SetValueForKey(info, "protocol", va("%i", PROTOCOL_VERSION), sizeof(info));
	Info_SetValueForKey(info, "address", address, sizeof(info));
	Info_SetValueForKey(info, "players", va("%i", count), sizeof(info));
	Info_SetValueForKey(info, "proxytarget", va("%i", proxy), sizeof(info));
	Info_SetValueForKey(info, "lan", va("%i", Master_IsLanGame() != FALSE), sizeof(info));

	int maxplayers = (int)sv_visiblemaxplayers.value;
	if (maxplayers < 0)
		maxplayers = g_psvs.maxclients;

	Info_SetValueForKey(info, "max", va("%i", maxplayers), sizeof(info));
	Info_SetValueForKey(info, "bots", va("%i", SV_GetFakeClientCount()), sizeof(info));

	COM_FileBase(com_gamedir, gd);
	Info_SetValueForKey(info, "gamedir", gd, sizeof(info));

#ifdef REHLDS_FIXES
	if (gEntityInterface.pfnGetGameDescription)
		Info_SetValueForKey(info, "description", gEntityInterface.pfnGetGameDescription(), ARRAYSIZE(info));
#else
	Info_SetValueForKey(info, "description", gEntityInterface.pfnGetGameDescription(), ARRAYSIZE(info));
#endif // REHLDS_FIXES
	// KTP: direct host_name.string instead of Cvar_VariableString hash lookup
	Info_SetValueForKey(info, "hostname", host_name.string, ARRAYSIZE(info));
	Info_SetValueForKey(info, "map", g_psv.name, ARRAYSIZE(info));

	const char *type;
	if (g_pcls.state)
		type = "l";
	else
		type = "d";
	Info_SetValueForKey(info, "type", type, sizeof(info));
	Info_SetValueForKey(info, "password", va("%i", iHasPW), sizeof(info));
	Info_SetValueForKey(info, "os", szOS, sizeof(info));
	Info_SetValueForKey(info, "secure", Steam_GSBSecure() ? "0" : "1", sizeof(info));

	if (gmodinfo.bIsMod)
	{
		Info_SetValueForKey(info, "mod", va("%i", 1), sizeof(info));
		Info_SetValueForKey(info, "modversion", va("%i", gmodinfo.version), sizeof(info));
		Info_SetValueForKey(info, "svonly", va("%i", gmodinfo.svonly), sizeof(info));
		Info_SetValueForKey(info, "cldll", va("%i", gmodinfo.cldll), sizeof(info));
	}

	MSG_WriteLong(&buf, 0xffffffff);
	MSG_WriteString(&buf, "infostringresponse");
	MSG_WriteString(&buf, info);
	NET_SendPacket(NS_SERVER, buf.cursize, (char *)buf.data, net_from);
}

NOXREF void SVC_Info(qboolean bDetailed)
{
	NOXREFCHECK;
	int i;
	int count = 0;
	sizebuf_t buf;
	unsigned char data[MAX_ROUTEABLE_PACKET];
	char szModURL_Info[512];
	char szModURL_DL[512];
	int mod_version;
	int mod_size;
	char gd[260];
	qboolean cldll;
	qboolean svonly;
	char szHLVersion[32];

	if (!g_psv.active)
		return;

	buf.buffername = "SVC_Info";
	buf.data = data;
	buf.maxsize = sizeof(data);
	buf.cursize = 0;
	buf.flags = SIZEBUF_ALLOW_OVERFLOW;

	for (i = 0; i < g_psvs.maxclients; i++)
	{
		client_t *client = &g_psvs.clients[i];
		if (client->active || client->spawned || client->connected)
			count++;
	}

	MSG_WriteLong(&buf, 0xffffffff);
	MSG_WriteByte(&buf, bDetailed ? S2A_INFO_DETAILED : S2A_INFO);

	if (noip)
	{
#ifdef _WIN32
		if (!noipx)
			MSG_WriteString(&buf, NET_AdrToString(net_local_ipx_adr));
		else
#endif // _WIN32

		MSG_WriteString(&buf, "LOOPBACK");
	}
	else
		MSG_WriteString(&buf, NET_AdrToString(net_local_adr));

	// KTP: direct host_name.string instead of Cvar_VariableString hash lookup
	MSG_WriteString(&buf, host_name.string);
	MSG_WriteString(&buf, g_psv.name);
	COM_FileBase(com_gamedir, gd);
	MSG_WriteString(&buf, gd);

#ifdef REHLDS_FIXES
	if (gEntityInterface.pfnGetGameDescription)
		MSG_WriteString(&buf, gEntityInterface.pfnGetGameDescription());
	else
		MSG_WriteString(&buf, "");
#else
	MSG_WriteString(&buf, gEntityInterface.pfnGetGameDescription());
#endif // REHLDS_FIXES

	MSG_WriteByte(&buf, count);
	int maxplayers = (int)sv_visiblemaxplayers.value;
	if (maxplayers < 0)
		maxplayers = g_psvs.maxclients;

	MSG_WriteByte(&buf, maxplayers);
	MSG_WriteByte(&buf, PROTOCOL_VERSION);

	if (bDetailed)
	{
		MSG_WriteByte(&buf, g_pcls.state != ca_dedicated ? 108 : 100);

#ifdef _WIN32
		MSG_WriteByte(&buf, 119);
#else
		MSG_WriteByte(&buf, 108);
#endif // _WIN32

		if (Q_strlen(sv_password.string) > 0 && Q_stricmp(sv_password.string, "none"))
			MSG_WriteByte(&buf, 1);
		else
			MSG_WriteByte(&buf, 0);

		if (SV_GetModInfo(szModURL_Info, szModURL_DL, &mod_version, &mod_size, &svonly, &cldll, szHLVersion))
		{
			MSG_WriteByte(&buf, 1);
			MSG_WriteString(&buf, szModURL_Info);
			MSG_WriteString(&buf, szModURL_DL);
			MSG_WriteString(&buf, "");
			MSG_WriteLong(&buf, mod_version);
			MSG_WriteLong(&buf, mod_size);
			MSG_WriteByte(&buf, svonly != FALSE);
			MSG_WriteByte(&buf, cldll != FALSE);
		}
		else
			MSG_WriteByte(&buf, 0);

		MSG_WriteByte(&buf, Steam_GSBSecure() != FALSE);
		MSG_WriteByte(&buf, SV_GetFakeClientCount());
	}
	NET_SendPacket(NS_SERVER, buf.cursize, (char *)buf.data, net_from);
}

typedef struct entcount_s
{
	int entdata;
	int playerdata;
} entcount_t;

//entcount_t ent_datacounts[32];

NOXREF void SVC_PlayerInfo(void)
{
	NOXREFCHECK;
	int i;
	int count = 0;
	client_t *client;
	sizebuf_t buf;
	unsigned char data[2048];

	if (!g_psv.active)
		return;

	if (g_psvs.maxclients <= 1)
		return;

	buf.buffername = "SVC_PlayerInfo";
	buf.data = data;
	buf.maxsize = sizeof(data);
	buf.cursize = 0;
	buf.flags = SIZEBUF_ALLOW_OVERFLOW;

	MSG_WriteLong(&buf, 0xffffffff);
	MSG_WriteByte(&buf, S2A_PLAYERS);

	for (i = 0; i < g_psvs.maxclients; i++)
	{
		client = &g_psvs.clients[i];
		if (client->active)
			count++;
	}

	MSG_WriteByte(&buf, count);

	count = 0;
	for (i = 0; i < g_psvs.maxclients; i++)
	{
		client = &g_psvs.clients[i];

		if (client->active)
		{
			MSG_WriteByte(&buf, ++count);
			MSG_WriteString(&buf, client->name);
			MSG_WriteLong(&buf, client->edict->v.frags);
			MSG_WriteFloat(&buf, (float)(realtime - client->netchan.connect_time));
		}
	}
	NET_SendPacket(NS_SERVER, buf.cursize, (char *)buf.data, net_from);
}

NOXREF void SVC_RuleInfo(void)
{
	NOXREFCHECK;
	int nNumRules;
	cvar_t *var;
	sizebuf_t buf;
	unsigned char data[8192];

	if (!g_psv.active)
		return;

	if (g_psvs.maxclients <= 1)
		return;

	buf.buffername = "SVC_RuleInfo";
	buf.data = data;
	buf.maxsize = sizeof(data);
	buf.cursize = 0;
	buf.flags = SIZEBUF_ALLOW_OVERFLOW;

	nNumRules = Cvar_CountServerVariables();
	if (!nNumRules)
		return;

	MSG_WriteLong(&buf, 0xffffffff);
	MSG_WriteByte(&buf, S2A_RULES);
	MSG_WriteShort(&buf, nNumRules);

	var = cvar_vars;
	while (var != NULL)
	{
		if (var->flags & FCVAR_SERVER)
		{
			MSG_WriteString(&buf, var->name);
			if (var->flags & FCVAR_PROTECTED)
			{
				if (Q_strlen(var->string) > 0 && Q_stricmp(var->string, "none"))
					MSG_WriteString(&buf, "1");
				else
					MSG_WriteString(&buf, "0");
			}
			else
				MSG_WriteString(&buf, var->string);
		}
		var = var->next;
	}
	NET_SendPacket(NS_SERVER, buf.cursize, (char *)buf.data, net_from);
}

int SVC_GameDllQuery(const char *s)
{
	int len;
	unsigned char data[4096];
	int valid;

	if (!g_psv.active || g_psvs.maxclients <= 1)
		return 0;

	Q_memset(data, 0, sizeof(data));
	len = 2044 - sizeof(data);
	valid = gEntityInterface.pfnConnectionlessPacket(&net_from, s, (char *) &data[4], &len);
	if (len && len <= 2044)
	{
		*(uint32 *)data = 0xFFFFFFFF; //connectionless packet
		NET_SendPacket(NS_SERVER, len + 4, data, net_from);
	}
	return valid;
}

void SV_FlushRedirect(void)
{
	unsigned char *data;
	sizebuf_t buf;

	if (sv_redirected == RD_PACKET)
	{
		int allocLen = Q_strlen(outputbuf) + 10;
		allocLen &= 0xFFFFFFFC;
		data = (unsigned char *)alloca(allocLen);

		buf.buffername = "Redirected Text";
		buf.data = data;
		buf.maxsize = Q_strlen(outputbuf) + 7;
		buf.cursize = 0;
		buf.flags = SIZEBUF_ALLOW_OVERFLOW;

		MSG_WriteLong(&buf, -1);
		MSG_WriteByte(&buf, A2A_PRINT);
		MSG_WriteString(&buf, outputbuf);
		MSG_WriteByte(&buf, 0);
		NET_SendPacket(NS_SERVER, buf.cursize, buf.data, sv_redirectto);
		outputbuf[0] = 0;
	}
	else
	{
		if (sv_redirected == RD_CLIENT)
		{
			MSG_WriteByte(&host_client->netchan.message, svc_print);
			MSG_WriteString(&host_client->netchan.message, outputbuf);
		}
		outputbuf[0] = 0;
	}
}

void SV_EndRedirect(void)
{
	SV_FlushRedirect();
	sv_redirected = RD_NONE;
}

void SV_BeginRedirect(redirect_t rd, netadr_t *addr)
{
	Q_memcpy(&sv_redirectto, addr, sizeof(sv_redirectto));
	sv_redirected = rd;
	outputbuf[0] = 0;
}

const int MAX_RCON_FAILURES_STORAGE = 32;
const int MAX_RCON_FAILURES = 20;

typedef struct rcon_failure_s
{
	qboolean active;
	qboolean shouldreject;
	netadr_t adr;
	int num_failures;
	float last_update;
	float failure_times[MAX_RCON_FAILURES];
	// KTP: this source's failure-audit budget, see SV_RconFailureAuditAllowed.
	float audit_window_start;
	int audits_in_window;
} rcon_failure_t;

rcon_failure_t g_rgRconFailures[MAX_RCON_FAILURES_STORAGE];

void SV_ResetRcon_f(void)
{
	Q_memset(g_rgRconFailures, 0, sizeof(g_rgRconFailures));
}

const int MAX_RCON_USERS = 128;
ipfilter_t rconusers[MAX_RCON_USERS];
int numrconusers = 0;

qboolean SV_CheckRconAllowed(const netadr_t *adr)
{
	if (numrconusers <= 0)
		return TRUE; // Rcon user list empty so assume allowed it for all

	for (int i = numrconusers - 1; i >= 0; i--)
	{
		ipfilter_t *curFilter = &rconusers[i];
		if (curFilter->compare.u32 == 0xFFFFFFFF || (*(uint32*)adr->ip & curFilter->mask) == curFilter->compare.u32)
			return TRUE;
	}

	return FALSE;
}

void SV_RconAddUser_f(void)
{
	if (Cmd_Argc() != 2)
	{
		Con_Printf("Usage: rcon_adduser <ipaddress/CIDR>\n"
			"ipaddress A.B.C.D/24 is equivalent to A.B.C.0 and A.B.C\n");
		return;
	}

	ipfilter_t tempFilter;
	if (!StringToFilter(Cmd_Argv(1), &tempFilter))
	{
		Con_Printf("Invalid IP address!\nUsage: rcon_adduser <ipaddress>\n");
		return;
	}

	int i = 0;
	for (; i < numrconusers; i++)
	{
		if (rconusers[i].mask == tempFilter.mask && rconusers[i].compare.u32 == tempFilter.compare.u32)
		{
			rconusers[i].cidr = tempFilter.cidr;
			return;
		}
	}

	if (numrconusers >= MAX_RCON_USERS)
	{
		Con_Printf("IP rcon users is full\n");
		return;
	}

	numrconusers++;
	rconusers[i].compare = tempFilter.compare;
	rconusers[i].mask = tempFilter.mask;
	rconusers[i].cidr = tempFilter.cidr;
}

void SV_RconDelUser_f(void)
{
	int argCount = Cmd_Argc();
	if (argCount != 2 && argCount != 3)
	{
		Con_Printf("Usage: rcon_deluser <ipaddress> {removeAll}\n"
				   "removeip <ipaddress/CIDR> {removeAll}\n"
				   "Use removeAll to delete all Rcon ip users which ipaddress or ipaddress/CIDR includes\n");

		return;
	}

	ipfilter_t f;

	if (!StringToFilter(Cmd_Argv(1), &f))
	{
		Con_Printf("Invalid IP address\n"
				   "Usage: rcon_deluser <ipaddress> {removeAll}\n"
				   "       rcon_deluser <ipaddress/CIDR> {removeAll}\n"
				   "Use removeAll to delete all Rcon ip users which ipaddress or ipaddress/CIDR includes\n");
		return;
	}

	bool found = false;
	for (int i = 0; i < numrconusers; i++)
	{
		if ((argCount == 2 && rconusers[i].mask == f.mask && rconusers[i].compare.u32 == f.compare.u32) ||
			(argCount == 3 && IsFilterIncludesAnotherFilter(f, rconusers[i])))
		{
			if (i + 1 < numrconusers)
				Q_memmove(&rconusers[i], &rconusers[i + 1], (numrconusers - (i + 1)) * sizeof(ipfilter_t));
			numrconusers--;
			rconusers[numrconusers].banTime = 0.0f;
			rconusers[numrconusers].banEndTime = 0.0f;
			rconusers[numrconusers].compare.u32 = 0;
			rconusers[numrconusers].mask = 0;
			found = true;
			--i;

			if (argCount == 2)
				break;
		}
	}

	if (found)
		Con_Printf("Rcon user IP removed.\n");

	else
	{
		Con_Printf("rcon_deluser: couldn't find %s.\n", Cmd_Argv(1));
	}
}

void SV_RconUsers_f(void)
{
	if (numrconusers <= 0)
	{
		Con_Printf("Rcon user IP list: empty\n");
		return;
	}

	bool isNew = Cmd_Argc() == 2;
	bool searchByFilter = isNew && isdigit(Cmd_Argv(1)[0]);
	ipfilter_t filter;

	if (searchByFilter)
	{
		if (!StringToFilter(Cmd_Argv(1), &filter))
			return;

		Con_Printf("Rcon user IP list for %s:\n", Cmd_Argv(1));
	}
	else
	{
		Con_Printf("Rcon user IP list:\n");
	}

	for (int i = 0; i < numrconusers; i++)
	{
		uint8 *b = rconusers[i].compare.octets;
		if (isNew)
		{
			if (!searchByFilter || IsFilterIncludesAnotherFilter(filter, rconusers[i]))
			{
				char strFilter[32];
				FilterToString(rconusers[i], strFilter);
				Con_Printf("%-18s\n", strFilter);
			}
		}
		else if (CanBeWrittenWithoutCIDR(rconusers[i]))
		{
			Con_Printf("%3i.%3i.%3i.%3i\n", b[0], b[1], b[2], b[3]);
		}
	}
}

void SV_AddFailedRcon(netadr_t *adr)
{
	int i;
	int best = 0;
	float best_update = -99999.0f;
	float time;
	qboolean found = FALSE;
	rcon_failure_t *r;
	int failed;

	if (sv_rcon_minfailures.value < 1.0f)
	{
		Cvar_SetValue("sv_rcon_minfailures", 1.0);
	}
	else if (sv_rcon_minfailures.value > 20.0f)
	{
		Cvar_SetValue("sv_rcon_minfailures", 20.0);
	}
	if (sv_rcon_maxfailures.value < 1.0f)
	{
		Cvar_SetValue("sv_rcon_maxfailures", 1.0);
	}
	else if (sv_rcon_maxfailures.value > 20.0f)
	{
		Cvar_SetValue("sv_rcon_maxfailures", 20.0);
	}
	if (sv_rcon_maxfailures.value < sv_rcon_minfailures.value)
	{
		float temp = sv_rcon_maxfailures.value;
		Cvar_SetValue("sv_rcon_maxfailures", sv_rcon_minfailures.value);
		Cvar_SetValue("sv_rcon_minfailures", temp);
	}
	if (sv_rcon_minfailuretime.value < 1.0f)
	{
		Cvar_SetValue("sv_rcon_minfailuretime", 1.0);
	}

	for (i = 0; i < MAX_RCON_FAILURES_STORAGE; i++)
	{
		r = &g_rgRconFailures[i];
		if (!r->active)
		{
			break;
		}
		if (NET_CompareAdr(r->adr, *adr))
		{
			found = TRUE;
			break;
		}
		time = (float)(realtime - r->last_update);
		if (time >= best_update)
		{
			best = i;
			best_update = time;
		}
	}

	// If no match found, take the oldest entry for usage
	if (i >= MAX_RCON_FAILURES_STORAGE)
	{
		r = &g_rgRconFailures[best];
	}

	// Prepare new or stale entry
	if (!found)
	{
		r->shouldreject = FALSE;
		r->num_failures = 0;
		r->audit_window_start = 0.0f;
		r->audits_in_window = 0;
		Q_memcpy(&r->adr, adr, sizeof(netadr_t));
	}
	else if (r->shouldreject)
	{
		return;
	}

	r->active = TRUE;
	r->last_update = (float)realtime;

	if (r->num_failures >= sv_rcon_maxfailures.value)
	{
#ifdef REHLDS_FIXES
		// FIXED: Accessing beyond array
		for (i = 0; i < sv_rcon_maxfailures.value - 1; i++)
		{
			r->failure_times[i] = r->failure_times[i + 1];
		}
		r->num_failures = sv_rcon_maxfailures.value - 1;
#else // REHLDS_FIXES
		for (i = 0; i < sv_rcon_maxfailures.value; i++)
		{
			r->failure_times[i] = r->failure_times[i + 1];
		}
		r->num_failures--;
#endif // REHLDS_FIXES
	}

	r->failure_times[r->num_failures] = (float)realtime;
	r->num_failures++;

	failed = 0;
	for (i = 0; i < r->num_failures; i++)
	{
		if (realtime - r->failure_times[i] <= sv_rcon_minfailuretime.value)
			failed++;
	}

	if (failed >= sv_rcon_minfailures.value)
	{
		Con_Printf("User %s will be banned for rcon hacking\n", NET_AdrToString(*adr));
		r->shouldreject = TRUE;
	}
}

qboolean SV_CheckRconFailure(netadr_t *adr)
{
	for (int i = 0; i < MAX_RCON_FAILURES_STORAGE; i++)
	{
		rcon_failure_t *r = &g_rgRconFailures[i];
		if (NET_CompareAdr(*adr, r->adr))
		{
			if (r->shouldreject)
				return TRUE;
		}
	}

	return FALSE;
}

// KTP: throttle for FAILED-rcon audit-chain calls. The failure branches are
// reachable by any internet scanner, so an unthrottled chain call would fan
// every probe out through the plugin layer (Discord). The global 1/s cap is
// the real guard. The per-IP tier below is best-effort only: the failure
// table fills solely on the bad-password path (BADCHALLENGE/NOSETPASSWORD
// spam never accumulates), and NET_CompareAdr includes the source port, so
// a scanner rotating ephemeral ports never matches its own entry. Note for
// any plugin consuming is_valid=false: 1/s = 60/min still exceeds Discord
// webhook limits — batch/dedup plugin-side, don't post per event.
// Every refusal is counted, and the next allowed audit takes the count in
// *suppressed, so one source's noise cannot hide another's attempts unseen.
// The per-source cap is a window rather than a lifetime count, so a source
// failing slowly and forever is still audited a few times a minute.
double g_ktp_rcon_audit_last;
uint32 g_ktp_rcon_audits_suppressed;
double g_ktp_rcon_audit_flush_last;

const float KTP_RCON_AUDIT_WINDOW = 60.0f;

qboolean SV_RconFailureAuditAllowed(netadr_t *adr, uint32 *suppressed)
{
	const int AUDIT_PER_IP_PER_WINDOW = 3;

	*suppressed = 0;
	if (realtime - g_ktp_rcon_audit_last < 1.0)
	{
		g_ktp_rcon_audits_suppressed++;
		return FALSE;
	}

	rcon_failure_t *source = NULL;
	for (int i = 0; i < MAX_RCON_FAILURES_STORAGE; i++)
	{
		rcon_failure_t *r = &g_rgRconFailures[i];
		if (!r->active)
			break;
		if (NET_CompareAdr(*adr, r->adr))
		{
			if (realtime - r->audit_window_start >= KTP_RCON_AUDIT_WINDOW)
			{
				r->audit_window_start = (float)realtime;
				r->audits_in_window = 0;
			}
			if (r->shouldreject || r->audits_in_window >= AUDIT_PER_IP_PER_WINDOW)
			{
				g_ktp_rcon_audits_suppressed++;
				return FALSE;
			}
			source = r;
			break;
		}
	}

	if (source)
		source->audits_in_window++;
	g_ktp_rcon_audit_last = realtime;
	*suppressed = g_ktp_rcon_audits_suppressed;
	g_ktp_rcon_audits_suppressed = 0;
	return TRUE;
}

// KTP: a suppressed count otherwise waits for the next allowed audit, which a
// lone slow source may never produce, and the Bad Rcon echo can be off.
void SV_KtpFlushSuppressedRconAudits(void)
{
	if (!g_ktp_rcon_audits_suppressed)
		return;
	if (realtime - g_ktp_rcon_audit_last < KTP_RCON_AUDIT_WINDOW
		|| realtime - g_ktp_rcon_audit_flush_last < KTP_RCON_AUDIT_WINDOW)
		return;

	uint32 n = g_ktp_rcon_audits_suppressed;
	g_ktp_rcon_audits_suppressed = 0;
	g_ktp_rcon_audit_flush_last = realtime;
	Con_Printf("KTP: %u failed rcon attempts were not audited (throttled) since the last audited one\n", n);
	Log_Printf("KTP: %u failed rcon attempts were not audited (throttled) since the last audited one\n", n);
}

#define RCON_RESULT_SUCCESS       0 // allow the rcon
#define RCON_RESULT_BADPASSWORD   1 // reject it, bad password
#define RCON_RESULT_BADCHALLENGE  2 // bad challenge
#define RCON_RESULT_BANNING       3 // decline it, banning for rcon hacking attempts
#define RCON_RESULT_NOSETPASSWORD 4 // rcon password is not set
#define RCON_RESULT_NOPRIVILEGE   5 // user attempt with valid password but is not privileged

int SV_Rcon_Validate(void)
{
	if (Cmd_Argc() < 3)
		return RCON_RESULT_BADPASSWORD;

	// Must have a password set to allow any rconning
	if (Q_strlen(rcon_password.string) == 0)
		return RCON_RESULT_NOSETPASSWORD;

	if (sv_rcon_banpenalty.value < 0.0f)
		Cvar_SetValue("sv_rcon_banpenalty", 0.0);

	if (SV_CheckRconFailure(&net_from))
	{
		Con_Printf("Banning %s for rcon hacking attempts\n", NET_AdrToString(net_from));
		SV_AutoBanAddress((float)(int)sv_rcon_banpenalty.value, net_from);
		return RCON_RESULT_BANNING;
	}

	if (!SV_CheckChallenge(&net_from, Q_atoi(Cmd_Argv(1))))
		return RCON_RESULT_BADCHALLENGE; // The client is spoofing...

	// If the pw does not match, then disallow command
	if (Q_strcmp(Cmd_Argv(2), rcon_password.string))
	{
		SV_AddFailedRcon(&net_from);
		return RCON_RESULT_BADPASSWORD;
	}

	if (!SV_CheckRconAllowed(&net_from))
	{
		Con_Printf("Banning %s for rcon attempts without privileged\n", NET_AdrToString(net_from));
		SV_AutoBanAddress((float)(int)sv_rcon_banpenalty.value, net_from);
		return RCON_RESULT_NOPRIVILEGE;
	}

	// Otherwise it's ok
	return RCON_RESULT_SUCCESS;
}

// KTP: an rcon packet is echoed to the console and the L-log, and the L-log goes out in clear
// UDP to every logaddress, so the echoed line never carries a password.
const char KTP_RCON_PASSWORD_PLACEHOLDER[] = "<rcon_password>";

struct ktp_redact_out_t
{
	char *buf;
	int size;
	int len;

	void put(const char *s, int n)
	{
		while (n-- > 0 && len < size - 1)
			buf[len++] = *s++;
		buf[len] = 0;
	}
	void put(const char *s) { put(s, Q_strlen(s)); }
	void placeholder() { put(KTP_RCON_PASSWORD_PLACEHOLDER); }
};

void SV_KtpScrubSecret(const char *text, const char *secret, char *out, int outSize)
{
	if (outSize <= 0)
		return;

	ktp_redact_out_t o = { out, outSize, 0 };
	out[0] = 0;
	int secretLen = secret ? Q_strlen(secret) : 0;
	while (*text)
	{
		if (secretLen > 0 && !Q_strncmp(text, secret, secretLen))
		{
			o.placeholder();
			text += secretLen;
			continue;
		}
		o.put(text++, 1);
	}
}

static bool SV_KtpIsSpace(char c)
{
	return (unsigned char)c <= ' ';
}

// Offset of a whole-word, case-insensitive "rcon_password" in [s, s + n), or -1.
static int SV_KtpFindPasswordCvar(const char *s, int n)
{
	const char name[] = "rcon_password";
	const int nameLen = sizeof(name) - 1;
	for (int i = 0; i + nameLen <= n; i++)
	{
		bool startOk = (i == 0 || SV_KtpIsSpace(s[i - 1]) || s[i - 1] == ';' || s[i - 1] == '"');
		bool endOk = (i + nameLen == n || SV_KtpIsSpace(s[i + nameLen]) || s[i + nameLen] == ';' || s[i + nameLen] == '"');
		if (startOk && endOk && !Q_strnicmp(&s[i], name, nameLen))
			return i;
	}
	return -1;
}

static bool SV_KtpIsChallengeToken(const char *s)
{
	if (*s == '-')
		s++;
	if (!*s)
		return false;
	for (; *s; s++)
	{
		if (*s < '0' || *s > '9')
			return false;
	}
	return true;
}

// The command part of the line: a token equal to the attempted password is replaced, and so is
// everything after a mention of rcon_password up to the end of that command, since that is the
// new password being set.
static void SV_KtpRedactRconCommand(const char *s, const char *attempted, ktp_redact_out_t &o)
{
	int attemptedLen = Q_strlen(attempted);
	bool dropping = false, dropped = false;

	while (*s)
	{
		if (*s == ';' || *s == '\n')
		{
			o.put(s++, 1);
			dropping = dropped = false;
			continue;
		}
		if (SV_KtpIsSpace(*s))
		{
			if (!dropping)
				o.put(s, 1);
			s++;
			continue;
		}

		bool quoted = (*s == '"');
		const char *start = quoted ? s + 1 : s;
		const char *end = start;
		if (quoted)
		{
			while (*end && *end != '"')
				end++;
		}
		else
		{
			while (!SV_KtpIsSpace(*end) && *end != ';' && *end != '"')
				end++;
		}
		const char *next = (quoted && *end == '"') ? end + 1 : end;
		int tokLen = end - start;

		if (dropping)
		{
			if (!dropped)
			{
				o.put(" ");
				o.placeholder();
				dropped = true;
			}
			s = next;
			continue;
		}

		int at = SV_KtpFindPasswordCvar(start, tokLen);
		if (at >= 0)
		{
			const int nameEnd = at + (sizeof("rcon_password") - 1);
			o.put(s, (start - s) + nameEnd);
			dropping = true;
			for (const char *t = start + nameEnd; t < end; t++)
			{
				if (!SV_KtpIsSpace(*t))
				{
					o.put(" ");
					o.placeholder();
					dropped = true;
					break;
				}
			}
			if (quoted && *end == '"')
				o.put("\"");
			s = next;
			continue;
		}

		if (attemptedLen > 0 && tokLen == attemptedLen && !Q_strncmp(start, attempted, tokLen))
		{
			o.put(s, start - s);
			o.placeholder();
			o.put(end, next - end);
		}
		else
		{
			o.put(s, next - s);
		}
		s = next;
	}
}

// Parses the packet the way SV_Rcon does: "rcon" <challenge> <password> <command>. The attempted
// password is replaced whether or not it was right, since a near miss is nearly the password, and
// so is a non-numeric challenge, which is where a client that omits the challenge puts it.
// Anything still equal to the live password after that is replaced wherever it appears.
void SV_KtpRedactRconLine(const char *rconBuff, const char *livePassword, char *out, int outSize)
{
	char work[1024];
	char staged[4096];
	char attempted[1024];

	if (outSize <= 0)
		return;

	Q_strncpy(work, rconBuff, sizeof(work) - 1);
	work[sizeof(work) - 1] = 0;
	attempted[0] = 0;

	ktp_redact_out_t o = { staged, sizeof(staged), 0 };
	staged[0] = 0;

	char *afterRcon = COM_Parse(work);
	char *afterChallenge = COM_Parse(afterRcon);
	bool challengeOk = afterChallenge && SV_KtpIsChallengeToken(com_token);
	char *afterPassword = COM_Parse(afterChallenge);
	if (afterPassword)
	{
		Q_strncpy(attempted, com_token, sizeof(attempted) - 1);
		attempted[sizeof(attempted) - 1] = 0;
	}

	if (!afterChallenge)
	{
		o.put(work);
	}
	else
	{
		if (challengeOk)
		{
			o.put(work, afterChallenge - work);
		}
		else
		{
			o.put(work, afterRcon - work);
			o.put(" ");
			o.placeholder();
		}

		if (!afterPassword)
		{
			o.put(afterChallenge);
		}
		else
		{
			// The validator compares only the parsed token, but a password typed with a ':' or
			// ',' in it parses short, so the rest of the typed word goes too.
			while (*afterPassword && !SV_KtpIsSpace(*afterPassword))
				afterPassword++;
			o.put(" ");
			o.placeholder();
			SV_KtpRedactRconCommand(afterPassword, attempted, o);
		}
	}

	SV_KtpScrubSecret(staged, livePassword, out, outSize);
}

// A client issued an rcom command
// Shift down the remaining args and redirect all Con_Printf
void SV_Rcon(netadr_t *net_from_)
{
	int		invalid;
	char	remaining[1024];
	char	rcon_buff[512];
	int		len;

	// Verify this user has access rights
	invalid = SV_Rcon_Validate();

	len = net_message.cursize - Q_strlen("rcon");
	if (len <= 0 || len >= sizeof(rcon_buff))
		return;

	Q_memcpy(rcon_buff, &net_message.data[Q_strlen("rcon")], len);
	rcon_buff[len] = 0;

	// KTP: extract the attempted command once, above the switch, so failed
	// attempts carry it too. Skips the 3 packet tokens ("rcon" challenge
	// password) — the password itself never reaches the hook. A malformed
	// packet (fewer tokens) audits as "".
	char *data;
	data = COM_Parse(rcon_buff);
	data = COM_Parse(data);
	data = COM_Parse(data);

	remaining[0] = 0;
	if (data)
	{
		Q_strncpy(remaining, data, sizeof(remaining) - 1);
		remaining[sizeof(remaining) - 1] = 0;
	}

#ifdef REHLDS_FIXES
	if (sv_rcon_condebug.value > 0.0f)
#endif
	{
		char logged[2048];
		SV_KtpRedactRconLine(rcon_buff, rcon_password.string, logged, sizeof(logged));
		if (invalid != RCON_RESULT_SUCCESS)
		{
			Con_Printf("Bad Rcon from %s:\n%s\n", NET_AdrToString(*net_from_), logged);
			Log_Printf("Bad Rcon: \"%s\" from \"%s\"\n", logged, NET_AdrToString(*net_from_));
		}
		else
		{
			Con_Printf("Rcon from %s:\n%s\n", NET_AdrToString(*net_from_), logged);
			Log_Printf("Rcon: \"%s\" from \"%s\"\n", logged, NET_AdrToString(*net_from_));
		}
	}

	// KTP: audit EVERY attempt with the real validity — the chain used to
	// fire only on success with is_valid hardcoded true, so bad-password /
	// banned / no-privilege attempts (the security-relevant ones) never
	// reached KTPAdminAudit. Failure audits fire BEFORE the packet redirect:
	// inside it, anything a handler prints (e.g. AMX runtime-error spew)
	// would be transmitted to the unauthenticated prober in the failure
	// reply. Throttled — see SV_RconFailureAuditAllowed.
	uint32 auditsSuppressed = 0;
	if (invalid != RCON_RESULT_SUCCESS && SV_RconFailureAuditAllowed(net_from_, &auditsSuppressed))
	{
		if (auditsSuppressed > 0)
		{
			Con_Printf("KTP: %u failed rcon attempts were not audited (throttled) before this one\n", auditsSuppressed);
			Log_Printf("KTP: %u failed rcon attempts were not audited (throttled) before this one\n", auditsSuppressed);
		}
		g_RehldsHookchains.m_SV_Rcon.callChain(SV_Rcon_hook_internal, remaining, NET_AdrToString(*net_from_), false);
	}

	SV_BeginRedirect(RD_PACKET, net_from_);

	// Success audits keep their .927 placement (inside the redirect, before
	// execution — handler output goes to the authenticated rcon sender).
	if (invalid == RCON_RESULT_SUCCESS)
	{
		g_RehldsHookchains.m_SV_Rcon.callChain(SV_Rcon_hook_internal, remaining, NET_AdrToString(*net_from_), true);
	}

	switch (invalid)
	{
	case RCON_RESULT_SUCCESS:
	{
		if (data)
		{
			// KTP: Set flag so commands can detect they're from RCON
			g_bRconCommand = 1;
			Cmd_ExecuteString(remaining, src_command);
			g_bRconCommand = 0;
		}
		else
		{
			Con_Printf("Empty rcon\n");
		}

		break;
	}
	case RCON_RESULT_BANNING:
	case RCON_RESULT_BADPASSWORD:
		Con_Printf("Bad rcon_password.\n");
		break;
	case RCON_RESULT_NOPRIVILEGE:
		Con_Printf("Bad rcon_password.\nNo privilege.\n");
		break;
	case RCON_RESULT_NOSETPASSWORD:
		Con_Printf("Bad rcon_password.\nNo password set for this server.\n");
		break;
	case RCON_RESULT_BADCHALLENGE:
		Con_Printf("Bad rcon_password.\nBad challenge.\n");
		break;
	}

	SV_EndRedirect();
}

void SV_ConnectionlessPacket(void)
{
	char *args;
	const char *c;

	MSG_BeginReading();
	MSG_ReadLong();
	args = MSG_ReadStringLine();
	Cmd_TokenizeString(args);
	c = Cmd_Argv(0);

	if (!Q_strcmp(c, "ping") || (c[0] == A2A_PING && (c[1] == 0 || c[1] == '\n')))
	{
		SVC_Ping();
	}
	else if (c[0] == A2A_ACK && (c[1] == 0 || c[1] == '\n'))
	{
		Con_NetPrintf("A2A_ACK from %s\n", NET_AdrToString(net_from));
	}
	else if (c[0] == A2A_GETCHALLENGE || c[0] == A2S_INFO || c[0] == A2S_PLAYER || c[0] == A2S_RULES ||
		c[0] == S2A_LOGSTRING || c[0] == M2S_REQUESTRESTART || c[0] == M2A_CHALLENGE)
		return;

	else if (!Q_stricmp(c, "log"))
	{
		if (sv_logrelay.value != 0.0f && Q_strlen(args) > 4)
		{
			const char *s = &args[Q_strlen("log ")];
			if (s && s[0])
			{
				Con_Printf("%s\n", s);
			}
		}
	}
	else if (!Q_strcmp(c, "getchallenge"))
	{
		SVC_GetChallenge();
	}
	else if (!Q_stricmp(c, "challenge"))
	{
		SVC_ServiceChallenge();
	}
	else if (!Q_strcmp(c, "connect"))
	{
		SV_ConnectClient();
	}
	else if (!Q_strcmp(c, "pstat"))
	{
		if (g_modfuncs.m_pfnPlayerStatus)
			g_modfuncs.m_pfnPlayerStatus(net_message.data, net_message.cursize);
	}
	else if (!Q_strcmp(c, "rcon"))
	{
		SV_Rcon(&net_from);
	}
	else
		SVC_GameDllQuery(args);
}

void SV_CheckRate(client_t *cl)
{
	if (sv_maxrate.value > 0.0f)
	{
		if (cl->netchan.rate > sv_maxrate.value)
		{
			if (sv_maxrate.value > MAX_RATE)
				cl->netchan.rate = MAX_RATE;
			else
				cl->netchan.rate = sv_maxrate.value;
		}
	}
	if (sv_minrate.value > 0.0f)
	{
		if (cl->netchan.rate < sv_minrate.value)
		{
			if (sv_minrate.value < MIN_RATE)
				cl->netchan.rate = MIN_RATE;
			else
				cl->netchan.rate = sv_minrate.value;
		}
	}
}

void SV_ProcessFile(client_t *cl, char *filename)
{
	customization_t *pList;
	resource_t *resource;
	unsigned char md5[16];
	qboolean bFound;

	if (filename[0] != '!')
	{
		Con_NetPrintf("Ignoring non-customization file upload of %s\n", filename);
		return;
	}

	if (!sv_allow_upload.value)
	{
		Con_NetPrintf("Ignoring incoming customization file upload of %s from %s\n", filename, NET_AdrToString(cl->netchan.remote_address));
		return;
	}

	COM_HexConvert(filename + 4, 32, md5);
	resource = cl->resourcesneeded.pNext;
	bFound = FALSE;
	while (resource != &cl->resourcesneeded)
	{
		if (!Q_memcmp(resource->rgucMD5_hash, md5, 16))
		{
			bFound = TRUE;
			break;
		}

		resource = resource->pNext;
	}

	if (!bFound)
	{
		Con_NetPrintf("%s:  Unrequested decal\n", __func__);
		return;
	}

	if (resource->nDownloadSize != cl->netchan.tempbuffersize)
	{
		Con_NetPrintf("%s:  Downloaded %i bytes for purported %i byte file\n", __func__, cl->netchan.tempbuffersize, resource->nDownloadSize);
		return;
	}

	int iCustomFlags = 0;

#ifdef REHLDS_FIXES
	if (!CustomDecal_Validate(cl->netchan.tempbuffer, cl->netchan.tempbuffersize))
	{
		Con_NetPrintf("Invalid custom decal from %s\n", cl->name);
		return;
	}

	iCustomFlags |= FCUST_VALIDATED;
#endif

	HPAK_AddLump(TRUE, "custom.hpk", resource, cl->netchan.tempbuffer, NULL);
	resource->ucFlags &= ~RES_WASMISSING;
	SV_MoveToOnHandList(resource);
	pList = cl->customdata.pNext;
	while (pList) {
		if (!Q_memcmp(pList->resource.rgucMD5_hash, resource->rgucMD5_hash, 16))
		{
			Con_DPrintf("Duplicate resource received and ignored.\n");
			return;
		}
		pList = pList->pNext;
	}

	iCustomFlags |= (FCUST_FROMHPAK | FCUST_WIPEDATA | RES_CUSTOM);
	if (!COM_CreateCustomization(&cl->customdata, resource, -1, iCustomFlags, NULL, NULL))
		Con_NetPrintf("Error parsing custom decal from %s\n", cl->name);
}

qboolean SV_FilterPacket(void)
{
	// sv_filterban filtering IP mode
	// -1: all players will be rejected without any exceptions
	//  0: no checks will happen
	//  1: all incoming players will be checked if they're IP banned (if they have an IP filter entry), if they are, they will be kicked

	qboolean bNegativeFilter = (sv_filterban.value == 1) ? TRUE : FALSE;

	for (int i = numipfilters - 1; i >= 0; i--)
	{
		ipfilter_t* curFilter = &ipfilters[i];
		if (curFilter->compare.u32 == 0xFFFFFFFF || curFilter->banEndTime == 0.0f || curFilter->banEndTime > realtime)
		{
			if ((*(uint32*)net_from.ip & curFilter->mask) == curFilter->compare.u32)
				return bNegativeFilter;
		}
		else
		{
			if (i < numipfilters - 1)
				Q_memmove(curFilter, &curFilter[1], sizeof(ipfilter_t) * (numipfilters - i - 1));

			--numipfilters;
		}
	}

	return !bNegativeFilter;
}

void SV_SendBan(void)
{
	char szMessage[64];
	Q_snprintf(szMessage, sizeof(szMessage), "You have been banned from this server.\n");

	SZ_Clear(&net_message);

	MSG_WriteLong(&net_message, -1);
	MSG_WriteByte(&net_message, 108);
	MSG_WriteString(&net_message, szMessage);
	NET_SendPacket(NS_SERVER, net_message.cursize, net_message.data, net_from);

	SZ_Clear(&net_message);
}

bool EXT_FUNC NET_GetPacketPreprocessor(uint8* data, unsigned int len, const netadr_t& srcAddr)
{
	return true;
}

// KTP: Forward declarations for profiling variables
// (defined later in this file, after SV_Frame_Internal)
extern double g_ktp_send_worst_client_time;
extern int g_ktp_send_worst_client_slot;
extern int g_ktp_send_client_count;
extern double g_ktp_send_worst_time_peak;   // interval peaks, reset in the summary block
extern int g_ktp_send_worst_slot_peak;
extern int g_ktp_send_count_peak;
extern int g_ktp_read_pkt_count;
extern int g_ktp_read_pkt_connectionless;
extern int g_ktp_read_pkt_client;
extern int g_ktp_read_pkt_fragment;
extern double g_ktp_read_time_recv;
extern double g_ktp_read_time_process;
extern double g_ktp_read_worst_pkt;

// KTP: Charge elapsed time to the read-phase process accumulator and advance t0.
// Rejected packets are charged too -- resetting t0 without charging hid ban and
// preprocess-flood cost, which is what [KTP_SPIKE_READ] exists to explain.
// Five call sites; the #ifndef REHLDS_FIXES one never compiles (that macro is
// unconditional in rehlds/CMakeLists.txt). Comment all five or none -- a tripwire on
// only some becomes the de-facto index, so a grep anchored on it undercounts.
static inline void KTP_ReadChargeProcess(double &t0, double &proc_acc, double &worst)
{
	double now = Sys_FloatTime();
	double elapsed = now - t0;
	proc_acc += elapsed;
	if (elapsed > worst) worst = elapsed;
	t0 = now;
}

void SV_ReadPackets(void)
{
	// KTP: Read phase detail profiling (use global set in SV_Frame_Internal)
	qboolean ktp_rp = g_ktp_profiling_enabled;

	// Reset read-detail globals only when profiling (spike logger only fires when profiling)
	if (ktp_rp) {
		g_ktp_read_pkt_count = 0;
		g_ktp_read_pkt_connectionless = 0;
		g_ktp_read_pkt_client = 0;
		g_ktp_read_pkt_fragment = 0;
		g_ktp_read_time_recv = 0.0;
		g_ktp_read_time_process = 0.0;
		g_ktp_read_worst_pkt = 0.0;
	}

	int ktp_pkt_total = 0, ktp_pkt_connless = 0, ktp_pkt_client = 0, ktp_pkt_frag = 0;
	double ktp_recv_acc = 0.0, ktp_proc_acc = 0.0, ktp_worst = 0.0;
	double ktp_t0 = 0.0, ktp_t1 = 0.0;

	if (ktp_rp)
		ktp_t0 = Sys_FloatTime();

	while (NET_GetPacket(NS_SERVER))
	{
		if (ktp_rp)
		{
			ktp_t1 = Sys_FloatTime();
			ktp_recv_acc += ktp_t1 - ktp_t0;
			ktp_t0 = ktp_t1;
		}

		ktp_pkt_total++;

#ifndef REHLDS_FIXES
		// Never compiled -- REHLDS_FIXES is unconditional in rehlds/CMakeLists.txt.
		// Share the accounting call so this copy cannot diverge unnoticed.
		if (SV_FilterPacket())
		{
			SV_SendBan();
			if (ktp_rp)
				KTP_ReadChargeProcess(ktp_t0, ktp_proc_acc, ktp_worst);
			continue;
		}
#endif

		bool pass = g_RehldsHookchains.m_PreprocessPacket.callChain(NET_GetPacketPreprocessor, net_message.data, net_message.cursize, net_from);
		if (!pass)
		{
			if (ktp_rp)
				KTP_ReadChargeProcess(ktp_t0, ktp_proc_acc, ktp_worst);
			continue;
		}

		if (*(uint32 *)net_message.data == 0xFFFFFFFF)
		{
			// Connectionless packet
			ktp_pkt_connless++;
			if (g_RehldsHookchains.m_SV_CheckConnectionLessRateLimits.callChain([](netadr_t& net_from, const uint8_t *, int) { return SV_CheckConnectionLessRateLimits(net_from); }, net_from, net_message.data, net_message.cursize))
			{
#ifdef REHLDS_FIXES
				if (SV_FilterPacket())
				{
					SV_SendBan();
					if (ktp_rp)
						KTP_ReadChargeProcess(ktp_t0, ktp_proc_acc, ktp_worst);
					continue;
				}
#endif

				Steam_HandleIncomingPacket(net_message.data, net_message.cursize, ntohl(*(u_long *)&net_from.ip[0]), htons(net_from.port));
				SV_ConnectionlessPacket();
			}

			if (ktp_rp)
				KTP_ReadChargeProcess(ktp_t0, ktp_proc_acc, ktp_worst);
			continue;
		}

		ktp_pkt_client++;

		for (int i = 0 ; i < g_psvs.maxclients; i++)
		{
			client_t *cl = &g_psvs.clients[i];
			if (!cl->connected && !cl->active && !cl->spawned)
			{
				continue;
			}

			if (NET_CompareAdr(net_from, cl->netchan.remote_address) != TRUE)
			{
				continue;
			}

			if (Netchan_Process(&cl->netchan))
			{
				if (g_psvs.maxclients == 1 || !cl->active || !cl->spawned || !cl->fully_connected)
				{
					cl->send_message = TRUE;
				}

				SV_ExecuteClientMessage(cl);
				gGlobalVariables.frametime = host_frametime;
			}

			if (Netchan_IncomingReady(&cl->netchan))
			{
				if (Netchan_CopyNormalFragments(&cl->netchan))
				{
					MSG_BeginReading();
					SV_ExecuteClientMessage(cl);
					ktp_pkt_frag++;
				}
				if (Netchan_CopyFileFragments(&cl->netchan))
				{
					host_client = cl;
					SV_ProcessFile(cl, cl->netchan.incomingfilename);
					ktp_pkt_frag++;
				}
			}
		}

		if (ktp_rp)
			KTP_ReadChargeProcess(ktp_t0, ktp_proc_acc, ktp_worst);
	}

	// KTP: Capture final NET_GetPacket time (the one that returned false)
	if (ktp_rp)
	{
		ktp_recv_acc += Sys_FloatTime() - ktp_t0;

		// Store results for spike logger
		g_ktp_read_pkt_count = ktp_pkt_total;
		g_ktp_read_pkt_connectionless = ktp_pkt_connless;
		g_ktp_read_pkt_client = ktp_pkt_client;
		g_ktp_read_pkt_fragment = ktp_pkt_frag;
		g_ktp_read_time_recv = ktp_recv_acc;
		g_ktp_read_time_process = ktp_proc_acc;
		g_ktp_read_worst_pkt = ktp_worst;
	}
}

void SV_CheckTimeouts(void)
{
	int i;
	client_t *cl;
	float droptime;

	droptime = realtime - sv_timeout.value;

	for (i = 0, cl = g_psvs.clients; i < g_psvs.maxclients; i++, cl++)
	{
		if (cl->fakeclient)
			continue;
		if (!cl->connected && !cl->active && !cl->spawned)
			continue;
		if (cl->netchan.last_received < droptime)
		{
			SV_BroadcastPrintf("%s timed out\n", cl->name);
			SV_DropClient(cl, FALSE, "Timed out");
		}
	}
}

int SV_CalcPing(client_t *cl)
{
	float ping;
	int i;
	int count;
	int back;
	client_frame_t *frame;
	int idx;

	if (cl->fakeclient)
	{
		return 0;
	}

	if (SV_UPDATE_BACKUP <= 31)
	{
		back = SV_UPDATE_BACKUP / 2;
		if (back <= 0)
		{
			return 0;
		}
	}
	else
	{
		back = 16;
	}

	ping = 0.0f;
	count = 0;
	for (i = 0; i < back; i++)
	{
		idx = cl->netchan.incoming_acknowledged + ~i;
		frame = &cl->frames[SV_UPDATE_MASK & idx];

		if (frame->ping_time > 0.0f)
		{
			ping += frame->ping_time;
			count++;
		}
	}

	if (count)
	{
		ping /= count;
		if (ping > 0.0f)
		{
			return ping * 1000.0f;
		}
	}
	return 0;
}

void EXT_FUNC SV_WriteFullClientUpdate_internal(IGameClient *client, char *info, size_t maxlen, sizebuf_t *sb, IGameClient *receiver)
{
	client_t* cl = client->GetClient();

#ifndef REHLDS_OPT_PEDANTIC
	unsigned char digest[16];

	MD5Context_t ctx;
	MD5Init(&ctx);
	MD5Update(&ctx, (unsigned char*)cl->hashedcdkey, sizeof(cl->hashedcdkey));
	MD5Final(digest, &ctx);
#endif

	MSG_WriteByte(sb, svc_updateuserinfo);
	MSG_WriteByte(sb, cl - g_psvs.clients);
	MSG_WriteLong(sb, cl->userid);
	MSG_WriteString(sb, info);

#ifndef REHLDS_OPT_PEDANTIC
	MSG_WriteBuf(sb, sizeof(digest), digest);
#else
	MSG_WriteBuf(sb, 16, cl->hashedcdkey);
#endif
}

void SV_SendFullClientUpdateForAll(client_t *client)
{
#ifdef REHLDS_FIXES
	auto oldHostClient = host_client;
	for (int i = 0; i < g_psvs.maxclients; i++)
	{
		host_client = &g_psvs.clients[i];
		if (host_client->fakeclient)
			continue;
		if (!host_client->connected)
			continue;

		SV_FullClientUpdate(client, &host_client->netchan.message);
	}
	host_client = oldHostClient;
#else
	SV_FullClientUpdate(client, &g_psv.reliable_datagram);
#endif
}

void SV_FullClientUpdate(client_t *cl, sizebuf_t *sb)
{
	char info[MAX_INFO_STRING];

#ifdef REHLDS_FIXES
	Info_CollectFields(info, cl->userinfo, MAX_INFO_STRING);
#else // REHLDS_FIXES
	Q_strncpy(info, cl->userinfo, sizeof(info) - 1);
	info[sizeof(info) - 1] = '\0';
	Info_RemovePrefixedKeys(info, '_');
#endif // REHLDS_FIXES

	g_RehldsHookchains.m_SV_WriteFullClientUpdate.callChain(SV_WriteFullClientUpdate_internal, GetRehldsApiClient(cl), info, MAX_INFO_STRING, sb, GetRehldsApiClient((sb == &g_psv.reliable_datagram) ? nullptr : host_client));
}

void EXT_FUNC SV_EmitEvents_api(IGameClient *cl, packet_entities_t *pack, sizebuf_t *ms)
{
	SV_EmitEvents_internal(cl->GetClient(), pack, ms);
}

void SV_EmitEvents(client_t *cl, packet_entities_t *pack, sizebuf_t *ms)
{
	g_RehldsHookchains.m_SV_EmitEvents.callChain(SV_EmitEvents_api, GetRehldsApiClient(cl), pack, ms);
}

void SV_EmitEvents_internal(client_t *cl, packet_entities_t *pack, sizebuf_t *msg)
{
	int i;
	int ev;
	event_state_t *es;
	event_info_t *info;
	entity_state_t *state;
	int ev_count = 0;
	int etofind;
	int c;
	event_args_t nullargs;

	Q_memset(&nullargs, 0, sizeof(event_args_t));

	es = &cl->events;

	for (ev = 0; ev < MAX_EVENT_QUEUE; ev++)
	{
		info = &es->ei[ev];

		if (info->index != 0)
		{
			ev_count++;
		}
	}

	if (ev_count == 0)
	{
		return;
	}

	if (ev_count > 31)
	{
		ev_count = 31;
	}

	for (ev = 0; ev < MAX_EVENT_QUEUE; ev++)
	{
		info = &es->ei[ev];

		if (info->index == 0)
		{
			continue;
		}

		etofind = info->entity_index;

		for (i = 0; i < pack->num_entities; i++)
		{
			state = &pack->entities[i];

			if (state->number == etofind)
			{
				break;
			}
		}

		if (i < pack->num_entities)
		{
			info->packet_index = i;
			info->args.ducking = 0;

			if (!(info->args.flags & FEVENT_ORIGIN))
			{
				info->args.origin[0] = 0.0f;
				info->args.origin[1] = 0.0f;
				info->args.origin[2] = 0.0f;
			}
			if (!(info->args.flags & FEVENT_ANGLES))
			{
				info->args.angles[0] = 0.0f;
				info->args.angles[1] = 0.0f;
				info->args.angles[2] = 0.0f;
			}
		}
		else
		{
			info->args.entindex = etofind;
			info->packet_index = pack->num_entities;
		}
	}

	MSG_WriteByte(msg, svc_event);
	MSG_StartBitWriting(msg);
	MSG_WriteBits(ev_count, 5);

	c = 0;

	for (ev = 0; ev < MAX_EVENT_QUEUE; ev++)
	{
		info = &es->ei[ev];

		if (info->index == 0)
		{
			info->packet_index = -1;
			info->entity_index = -1;
			continue;
		}

		if (c < ev_count)
		{
			MSG_WriteBits(info->index, 10);

			if (info->packet_index != -1)
			{
				MSG_WriteBits(1, 1);
				MSG_WriteBits(info->packet_index, 11);
				if (Q_memcmp(&nullargs, &info->args, sizeof(event_args_t)))
				{
					MSG_WriteBits(1, 1);
					DELTA_WriteDelta((byte *)&nullargs, (byte *)&info->args, TRUE, g_peventdelta, NULL);
				}
				else
				{
					MSG_WriteBits(0, 1);
				}
			}
			else
			{
				MSG_WriteBits(0, 1);
			}

			if (info->fire_time == 0.0f)
			{
				MSG_WriteBits(0, 1);
			}
			else
			{
				MSG_WriteBits(1, 1);
				MSG_WriteBits(info->fire_time * 100.0f, 16);
			}
		}

		info->index = 0;
		info->packet_index = -1;
		info->entity_index = -1;

		c++;
	}
	MSG_EndBitWriting(msg);
}

int fatbytes;
unsigned char fatpvs[MAX_MAP_LEAFS / 8];

int fatpasbytes;
unsigned char fatpas[MAX_MAP_LEAFS / 8];

void SV_AddToFatPVS(vec_t *org, mnode_t *node)
{
	while (node->contents >= 0)
	{
		mplane_t *plane = node->plane;
		float d = plane->normal[2] * org[2] + plane->normal[1] * org[1] + plane->normal[0] * org[0] - plane->dist;
		if (d <= 8.0f)
		{
			if (d >= -8.0f)
			{
				SV_AddToFatPVS(org, node->children[0]);
				node = node->children[1];
			}
			else
			{
				node = node->children[1];
			}
		}
		else
		{
			node = node->children[0];
		}
	}
	if (node->contents != CONTENTS_SOLID)
	{
		unsigned char *pvs = Mod_LeafPVS((mleaf_t *)node, g_psv.worldmodel);
		for (int i = 0; i < fatbytes; i++)
			fatpvs[i] |= pvs[i];
	}
}

unsigned char* EXT_FUNC SV_FatPVS(float *org)
{
#ifdef REHLDS_FIXES
	if (gPVS)
		fatbytes = gPVSRowBytes;
	else
#endif // REHLDS_FIXES
		fatbytes = (g_psv.worldmodel->numleafs + 31) >> 3;

	if (fatbytes >= (MAX_MAP_LEAFS / 8))
		Sys_Error("%s: MAX_MAP_LEAFS limit exceeded\n", __func__);

	Q_memset(fatpvs, 0, fatbytes);
	SV_AddToFatPVS(org, g_psv.worldmodel->nodes);
	return fatpvs;
}

void SV_AddToFatPAS(vec_t *org, mnode_t *node)
{
	int i;
	unsigned char *pas;
	mplane_t *plane;
	float d;

	while (node->contents >= 0)
	{
		plane = node->plane;
		d = org[0] * plane->normal[0] +
			org[1] * plane->normal[1] +
			org[2] * plane->normal[2] - plane->dist;

		if (d > 8.0f)
		{
			node = node->children[0];
		}
		else if (d < -8.0f)
		{
			node = node->children[1];
		}
		else
		{
			SV_AddToFatPAS(org, node->children[0]);
			node = node->children[1];
		}
	}

	if (node->contents == CONTENTS_SOLID)
	{
		return;
	}

	int leafnum = (mleaf_t *)node - g_psv.worldmodel->leafs;
	pas = CM_LeafPAS(leafnum);

	for (i = 0; i < fatpasbytes; ++i)
	{
		fatpas[i] |= pas[i];
	}
}

unsigned char* EXT_FUNC SV_FatPAS(float *org)
{
#ifdef REHLDS_FIXES
	if (gPAS)
		fatpasbytes = gPVSRowBytes;
	else
#endif // REHLDS_FIXES
		fatpasbytes = (g_psv.worldmodel->numleafs + 31) >> 3;

	if (fatpasbytes >= (MAX_MAP_LEAFS / 8))
		Sys_Error("%s: MAX_MAP_LEAFS limit exceeded\n", __func__);

	Q_memset(fatpas, 0, fatpasbytes);
	SV_AddToFatPAS(org, g_psv.worldmodel->nodes);
	return fatpas;
}

int SV_PointLeafnum(vec_t *p)
{
	mleaf_t *mleaf = Mod_PointInLeaf(p, g_psv.worldmodel);
	return mleaf ? (mleaf - g_psv.worldmodel->leafs) : 0;
}

void TRACE_DELTA(char *fmt, ...)
{
}

deltacallback_t g_svdeltacallback;

void SV_SetCallback(int num, qboolean remove, qboolean custom, int *numbase, qboolean full, int offset)
{
	g_svdeltacallback.num = num;
	g_svdeltacallback.remove = remove;
	g_svdeltacallback.custom = custom;
	g_svdeltacallback.numbase = numbase;
	g_svdeltacallback.full = full;
	g_svdeltacallback.newbl = FALSE;
	g_svdeltacallback.newblindex = 0;
	g_svdeltacallback.offset = offset;
}

void SV_SetNewInfo(int newblindex)
{
	g_svdeltacallback.newbl = TRUE;
	g_svdeltacallback.newblindex = newblindex;
}

void SV_WriteDeltaHeader(int num, qboolean remove, qboolean custom, int *numbase, qboolean newbl, int newblindex, qboolean full, int offset)
{
	int delta;

	delta = num - *numbase;
	if (full)
	{
		if (delta == 1)
		{
			MSG_WriteBits(1, 1);
		}
		else
		{
			MSG_WriteBits(0, 1);
		}
	}
	else
	{
		MSG_WriteBits((remove != 0) ? 1 : 0, 1);
	}

	if (!full || delta != 1)
	{
		if (delta <= 0 || delta > 63)
		{
			MSG_WriteBits(1u, 1);
			MSG_WriteBits(num, 11);
		}
		else
		{
			MSG_WriteBits(0, 1);
			MSG_WriteBits(delta, 6);
		}
	}

	*numbase = num;
	if (!remove)
	{
		MSG_WriteBits(custom != 0, 1);
		if (g_psv.instance_baselines->number)
		{
			if (newbl)
			{
				MSG_WriteBits(1u, 1);
				MSG_WriteBits(newblindex, 6);
			}
			else
			{
				MSG_WriteBits(0, 1);
			}
		}
		if (full && !newbl)
		{
			if (offset)
			{
				MSG_WriteBits(1u, 1);
				MSG_WriteBits(offset, 6);
			}
			else
			{
				MSG_WriteBits(0, 1);
			}
		}
	}
}

void SV_InvokeCallback(void)
{
	SV_WriteDeltaHeader(
		g_svdeltacallback.num,
		g_svdeltacallback.remove,
		g_svdeltacallback.custom,
		g_svdeltacallback.numbase,
		g_svdeltacallback.newbl,
		g_svdeltacallback.newblindex,
		g_svdeltacallback.full,
		g_svdeltacallback.offset
	);
}

int SV_FindBestBaseline(int index, entity_state_t ** baseline, entity_state_t *to, int num, qboolean custom)
{
	int bestbitnumber;
	delta_t* delta;

	if (custom)
	{
		delta = g_pcustomentitydelta;
	}
	else
	{
		if (SV_IsPlayerIndex(num))
			delta = g_pplayerdelta;
		else
			delta = g_pentitydelta;
	}

	bestbitnumber = DELTA_TestDelta((byte *)*baseline, (byte *)&to[index], delta);
	bestbitnumber -= 6;

	int i = 0;
	int bitnumber = 0;
	int bestfound = index;

	for (i = index - 1; bestbitnumber > 0 && i >= 0 && (index - i) <= 64; i--)
	{
		if (to[index].entityType == to[i].entityType)
		{
			bitnumber = DELTA_TestDelta((byte *)&to[i], (byte *)&to[index], delta);

			if (bitnumber < bestbitnumber)
			{
				bestbitnumber = bitnumber;
				bestfound = i;
			}
		}
	}

	if (index != bestfound)
		*baseline = &to[bestfound];

	return index - bestfound;
}

int EXT_FUNC SV_CreatePacketEntities_api(sv_delta_t type, IGameClient *client, packet_entities_t *to, sizebuf_t *msg)
{
	return SV_CreatePacketEntities_internal(type, client->GetClient(), to, msg);
}

int SV_CreatePacketEntities(sv_delta_t type, client_t *client, packet_entities_t *to, sizebuf_t *msg)
{
	return g_RehldsHookchains.m_SV_CreatePacketEntities.callChain(SV_CreatePacketEntities_api, type, GetRehldsApiClient(client), to, msg);
}

// Computes either a compressed, or uncompressed delta buffer for the client
// Returns the size IN BITS of the message buffer created
int SV_CreatePacketEntities_internal(sv_delta_t type, client_t *client, packet_entities_t *to, sizebuf_t *msg)
{
	edict_t *ent;
	client_frame_t *fromframe;
	packet_entities_t *from;		// Entity packet for that frame
	delta_t	*delta;
	int		oldindex, newindex;
	int		oldnum, newnum;
	int		oldmax;
	qboolean custom = FALSE;
	int		offset;
	int		numbase = 0;

	// fix for https://github.com/dreamstalker/rehlds/issues/24
#ifdef REHLDS_FIXES
	int baselineToIdx = -1; //index of the baseline in to->entities[]
	uint64 toBaselinesForceMask[MAX_PACKET_ENTITIES];
#endif

	// See if this is a full update
	if (type == sv_packet_delta)
	{
		// This is the frame that we are going to delta update from
		fromframe = &client->frames[SV_UPDATE_MASK & client->delta_sequence];
		from = &fromframe->entities;
		_mm_prefetch((const char*)&from->entities[0], _MM_HINT_T0);
		_mm_prefetch(((const char*)&from->entities[0]) + 64, _MM_HINT_T0);
		oldmax = fromframe->entities.num_entities;

		MSG_WriteByte(msg, svc_deltapacketentities);    // This is a delta
		MSG_WriteShort(msg, to->num_entities);          // This is how many ents are in the new packet
		MSG_WriteByte(msg, client->delta_sequence);     // This is the sequence # that we are updating from
	}
	else
	{
		oldmax = 0;	// no delta update
		from = NULL;

		MSG_WriteByte(msg, svc_packetentities);         // Just a packet update.
		MSG_WriteShort(msg, to->num_entities);          // This is the # of entities we are sending.
	}

	newindex = 0; // index in to->entities
	oldindex = 0; // index in from->entities

	MSG_StartBitWriting(msg);

	while (newindex < to->num_entities || oldindex < oldmax)
	{
		newnum = (newindex >= to->num_entities) ? ENTITY_SENTINEL : to->entities[newindex].number;
		oldnum = (!from || oldindex >= oldmax)  ? ENTITY_SENTINEL : from->entities[oldindex].number; // FIXED: from can be null

		// this is a delta update of the entity from old position
		if (newnum == oldnum)
		{
			// delta update from old position
			// because the force parm is false, this will not result
			// in any bytes being emitted if the entity has not changed at all
			// note that players are always 'newentities', this updates their oldorigin always
			// and prevents warping

			entity_state_t *baseline = &to->entities[newindex];
			custom = (baseline->entityType == ENTITY_BEAM) ? TRUE : FALSE;
			SV_SetCallback(newnum, FALSE, custom, &numbase, FALSE, 0);
			DELTA_WriteDelta((uint8 *)&from->entities[oldindex], (uint8 *)baseline, FALSE, custom ? g_pcustomentitydelta : (SV_IsPlayerIndex(newnum) ? g_pplayerdelta : g_pentitydelta), &SV_InvokeCallback);
			oldindex++;
			_mm_prefetch((const char*)&from->entities[oldindex], _MM_HINT_T0);
			_mm_prefetch(((const char*)&from->entities[oldindex]) + 64, _MM_HINT_T0);
			newindex++;
			continue;
		}

		// Figure out how we want to update the entity
		// This is a new entity, send it from the baseline
		if (newnum < oldnum)
		{
			//
			// If the entity was not in the old packet (oldnum == 9999),
			// then delta from the baseline since this is a new entity

			ent = EDICT_NUM(newnum);
			custom = (to->entities[newindex].entityType == ENTITY_BEAM) ? TRUE : FALSE;

			if (from == NULL)
				SV_SetCallback(newnum, FALSE, custom, &numbase, TRUE, 0);
			else
				SV_SetCallback(newnum, FALSE, custom, &numbase, FALSE, 0);

			// this is a new entity, send it from the baseline
			entity_state_t *baseline = &g_psv.baselines[newnum];

			if (sv_instancedbaseline.value && g_psv.instance_baselines->number != 0 && newnum > sv_lastnum)
			{
				for (int i = 0; i < g_psv.instance_baselines->number; i++)
				{
					if (g_psv.instance_baselines->classname[i] == ent->v.classname)
					{
						SV_SetNewInfo(i);
						baseline = &g_psv.instance_baselines->baseline[i];
						break;
					}
				}
			}
			else
			{
				// If this is full update
				if (!from)
				{
					offset = SV_FindBestBaseline(newindex, &baseline, to->entities, newnum, custom);
					_mm_prefetch((const char*)baseline, _MM_HINT_T0);
					_mm_prefetch(((const char*)baseline) + 64, _MM_HINT_T0);
					if (offset)
						SV_SetCallback(newnum, FALSE, custom, &numbase, TRUE, offset);

					// fix for https://github.com/dreamstalker/rehlds/issues/24
#ifdef REHLDS_FIXES
					if (offset)
						baselineToIdx = newindex - offset;
#endif
				}
			}

			delta = custom ? g_pcustomentitydelta : (SV_IsPlayerIndex(newnum) ? g_pplayerdelta : g_pentitydelta);

			// fix for https://github.com/dreamstalker/rehlds/issues/24
#ifdef REHLDS_FIXES
			DELTA_WriteDeltaForceMask(
				(uint8 *)baseline,
				(uint8 *)&to->entities[newindex],
				TRUE,
				delta,
				&SV_InvokeCallback,
				baselineToIdx != -1 ? &toBaselinesForceMask[baselineToIdx] : NULL
			);
			baselineToIdx = -1;

			uint64 origMask = DELTA_GetOriginalMask(delta);
			uint64 usedMask = DELTA_GetMaskU64(delta);
			uint64 diffMask = origMask ^ usedMask;

			// Remember changed fields that was marked in original mask, but unmarked by the conditional encoder
			toBaselinesForceMask[newindex] = diffMask & origMask;

#else // REHLDS_FIXES
			DELTA_WriteDelta(
				(uint8 *)baseline,
				(uint8 *)&to->entities[newindex],
				TRUE,
				delta,
				&SV_InvokeCallback
				);
#endif // REHLDS_FIXES

			newindex++;
			continue;
		}

		// the old entity isn't present in the new message
		if (newnum > oldnum)
		{
			//
			// If the entity was in the old list, but is not in the new list (newnum == 9999),
			// then construct a special remove message

			// remove = TRUE, tell the client that entity was removed from server
			SV_WriteDeltaHeader(oldnum, TRUE, FALSE, &numbase, FALSE, 0, FALSE, 0);
			oldindex++;
			_mm_prefetch((const char*)&from->entities[oldindex], _MM_HINT_T0);
			_mm_prefetch(((const char*)&from->entities[oldindex]) + 64, _MM_HINT_T0);
			continue;
		}
	}

	// No more entities.. (end of packet entities)
	MSG_WriteBits(0, 16);

	MSG_EndBitWriting(msg);
	return msg->cursize;
}

void SV_EmitPacketEntities(client_t *client, packet_entities_t *to, sizebuf_t *msg)
{
	// The delta baseline is ack-driven: delta_sequence comes from the client's own packet
	// and indexes client->frames[], so a pause transition cannot staleness it. -1 (nothing
	// acked yet) is the only case that needs nodelta.
	sv_delta_t deltaType;
	if (client->delta_sequence == -1) {
		deltaType = sv_packet_nodelta;
	} else {
		deltaType = sv_packet_delta;
		// KTP: an ack older than the frame ring is masked into a wrong baseline
		// below and the client answers with FlushEntityPacket. Counted, not fixed.
		if (g_ktp_profiling_enabled
			&& ((client->netchan.outgoing_sequence - client->delta_sequence) & 0xff) >= SV_UPDATE_BACKUP)
			KTP_NetClientStaleDelta(client - g_psvs.clients, client->proxy);
	}
	SV_CreatePacketEntities(deltaType, client, to, msg);
}

qboolean SV_ShouldUpdatePing(client_t *client)
{
	if (client->proxy)
	{
		if (realtime < client->nextping)
			return FALSE;

		client->nextping = realtime + 2.0;
		return TRUE;
	}

	//useless call
	//SV_CalcPing(client);

	return client->lastcmd.buttons & IN_SCORE;
}

NOXREF qboolean SV_HasEventsInQueue(client_t *client)
{
	NOXREFCHECK;
	int i;
	event_state_t *es;
	event_info_t *ei;

	es = &client->events;

	for (i = 0; i < MAX_EVENT_QUEUE; i++)
	{
		ei = &es->ei[i];

		if (ei->index)
			return TRUE;
	}
	return FALSE;
}

void SV_GetNetInfo(client_t *client, int *ping, int *packet_loss)
{
	static uint16 lastping[32];
	static uint8 lastloss[32];

	int i = client - g_psvs.clients;
	if (realtime >= client->nextping)
	{
		client->nextping = realtime + 2.0;
		lastping[i] = SV_CalcPing(client);
		lastloss[i] = client->packet_loss;
	}

	*ping = lastping[i];
	*packet_loss = lastloss[i];
}

// KTP: masks keyed by headnode rather than entity, because the answer depends
// only on the node; a relink that keeps the node reuses its mask.
cvar_t ktp_headnode_mask = { "ktp_headnode_mask", "1", 0, 0.0f, NULL };

#define KTP_HNV_BUDGET_BYTES (16 * 1024 * 1024)

static struct
{
	model_t *world;
	mnode_t *nodes;
	mleaf_t *leafs;
	int numnodes;
	int numleafs;
	ktp_hnv_mask_t **byNode;
	int *scratch;
	int bytes;
} s_ktp_hnv;

static void *KTP_HnvAlloc(int size)
{
	return Mem_ZeroMalloc(size);
}

void KTP_HeadnodeMaskReset()
{
	if (s_ktp_hnv.byNode)
	{
		for (int i = 0; i < s_ktp_hnv.numnodes; i++)
		{
			ktp_hnv_mask_t *m = s_ktp_hnv.byNode[i];
			if (!m)
				continue;
			if (m->bits)
				Mem_Free(m->bits);
			if (m->order)
				Mem_Free(m->order);
			Mem_Free(m);
		}
		Mem_Free(s_ktp_hnv.byNode);
	}

	if (s_ktp_hnv.scratch)
		Mem_Free(s_ktp_hnv.scratch);

	Q_memset(&s_ktp_hnv, 0, sizeof(s_ktp_hnv));
}

qboolean KTP_HeadnodeVisible(int headnode, unsigned char *visbits, int *first_visible_leafnum)
{
	model_t *w = g_psv.worldmodel;

	if (s_ktp_hnv.world != w || s_ktp_hnv.nodes != w->nodes || s_ktp_hnv.leafs != w->leafs
		|| s_ktp_hnv.numnodes != w->numnodes || s_ktp_hnv.numleafs != w->numleafs)
	{
		KTP_HeadnodeMaskReset();
		s_ktp_hnv.world = w;
		s_ktp_hnv.nodes = w->nodes;
		s_ktp_hnv.leafs = w->leafs;
		s_ktp_hnv.numnodes = w->numnodes;
		s_ktp_hnv.numleafs = w->numleafs;
	}

	if (headnode < 0 || headnode >= s_ktp_hnv.numnodes || s_ktp_hnv.numleafs <= 0)
		return CM_HeadnodeVisible(&w->nodes[headnode], visbits, first_visible_leafnum);

	if (!s_ktp_hnv.byNode)
	{
		s_ktp_hnv.byNode = (ktp_hnv_mask_t **)Mem_ZeroMalloc(s_ktp_hnv.numnodes * sizeof(ktp_hnv_mask_t *));
		s_ktp_hnv.scratch = (int *)Mem_ZeroMalloc(s_ktp_hnv.numleafs * sizeof(int));
		if (!s_ktp_hnv.byNode || !s_ktp_hnv.scratch)
		{
			KTP_HeadnodeMaskReset();
			return CM_HeadnodeVisible(&w->nodes[headnode], visbits, first_visible_leafnum);
		}
	}

	ktp_hnv_mask_t *m = s_ktp_hnv.byNode[headnode];
	if (!m)
	{
		m = (ktp_hnv_mask_t *)Mem_ZeroMalloc(sizeof(ktp_hnv_mask_t));
		if (!m)
			return CM_HeadnodeVisible(&w->nodes[headnode], visbits, first_visible_leafnum);

		// Past the budget a node keeps the walk rather than growing memory without bound.
		if (s_ktp_hnv.bytes > KTP_HNV_BUDGET_BYTES)
			m->fallback = 1;
		else
			s_ktp_hnv.bytes += KTP_HnvBuild(m, &w->nodes[headnode], w->leafs, s_ktp_hnv.numleafs, s_ktp_hnv.scratch, KTP_HnvAlloc);

		s_ktp_hnv.byNode[headnode] = m;
	}

	if (m->fallback)
		return CM_HeadnodeVisible(&w->nodes[headnode], visbits, first_visible_leafnum);

	return KTP_HnvTest(m, visbits, first_visible_leafnum);
}

int EXT_FUNC SV_CheckVisibility(edict_t *entity, unsigned char *pset)
{
	int leaf;

	if (!pset)
		return 1;

	if (entity->headnode < 0)
	{
		for (int i = 0; i < entity->num_leafs; i++)
		{
			leaf = entity->leafnums[i];
			if (pset[leaf >> 3] & (1 << (leaf & 7)))
				return 1;
		}
		return 0;
	}
	else
	{
		for (int i = 0; i < 48; i++)
		{
			leaf = entity->leafnums[i];
			if (leaf == -1)
				break;

			if (pset[leaf >> 3] & (1 << (leaf & 7)))
				return 1;
		}

		qboolean visible = (ktp_headnode_mask.value != 0.0f)
			? KTP_HeadnodeVisible(entity->headnode, pset, &leaf)
			: CM_HeadnodeVisible(&g_psv.worldmodel->nodes[entity->headnode], pset, &leaf);

		if (visible)
		{
			entity->leafnums[entity->num_leafs] = leaf;
			entity->num_leafs = (entity->num_leafs + 1) % 48;
			return 2;
		}

		return 0;
	}
}

void EXT_FUNC SV_EmitPings_hook(IGameClient *cl, sizebuf_t *msg)
{
	SV_EmitPings_internal(cl->GetClient(), msg);
}

void SV_EmitPings(client_t *client, sizebuf_t *msg) {
	g_RehldsHookchains.m_SV_EmitPings.callChain(SV_EmitPings_hook, GetRehldsApiClient(client), msg);
}

void EXT_FUNC SV_EmitPings_internal(client_t *client, sizebuf_t *msg)
{
	int ping;
	int packet_loss;

	MSG_WriteByte(msg, svc_pings);
	MSG_StartBitWriting(msg);
	for (int i = 0; i < g_psvs.maxclients; i++)
	{
		client_t *cl = &g_psvs.clients[i];
		if (!cl->active)
			continue;

		SV_GetNetInfo(cl, &ping, &packet_loss);
		MSG_WriteBits(1, 1);
		MSG_WriteBits(i, 5);
		MSG_WriteBits(ping, 12);
		MSG_WriteBits(packet_loss, 7);
	}

	MSG_WriteBits(0, 1);
	MSG_EndBitWriting(msg);
}

void SV_WriteEntitiesToClient(client_t *client, sizebuf_t *msg)
{
	client_frame_t *frame = &client->frames[SV_UPDATE_MASK & client->netchan.outgoing_sequence];

	unsigned char *pvs = NULL;
	unsigned char *pas = NULL;
	gEntityInterface.pfnSetupVisibility((edict_t*)client->pViewEntity, client->edict, &pvs, &pas);
	unsigned char *pSet = pvs;

	packet_entities_t *pack = &frame->entities;

	// for REHLDS_OPT_PEDANTIC: Allocate the MAX_PACKET_ENTITIES ents in the frame's storage
	// This allows us to avoid intermediate 'fullpack' storage
#ifdef REHLDS_OPT_PEDANTIC
	SV_AllocPacketEntities(frame, MAX_PACKET_ENTITIES);
	packet_entities_t *curPack = &frame->entities;
	curPack->num_entities = 0;
#else
	SV_ClearPacketEntities(frame);
	full_packet_entities_t fullpack;
	fullpack.num_entities = 0;
	full_packet_entities_t* curPack = &fullpack;
#endif // REHLDS_OPT_PEDANTIC

	qboolean sendping = SV_ShouldUpdatePing(client);
	int flags = client->lw != 0;

	int e;
	for (e = 1; e <= g_psvs.maxclients; e++)
	{
		client_t *cl = &g_psvs.clients[e - 1];
		if ((!cl->active && !cl->spawned) || cl->proxy)
			continue;

		qboolean add = gEntityInterface.pfnAddToFullPack(&curPack->entities[curPack->num_entities], e, &g_psv.edicts[e], host_client->edict, flags, TRUE, pSet);
		if (add)
			++curPack->num_entities;
	}

	for (; e < g_psv.num_edicts; e++)
	{
		if (curPack->num_entities >= MAX_PACKET_ENTITIES)
		{
			Con_DPrintf("Too many entities in visible packet list.\n");
			break;
		}

		edict_t* ent = &g_psv.edicts[e];

		// KTP: Always let game DLL's AddToFullPack decide entity visibility
		// PEDANTIC pre-filters by modelindex/EF_NODRAW which can break DoD wall penetration
		qboolean add = gEntityInterface.pfnAddToFullPack(&curPack->entities[curPack->num_entities], e, &g_psv.edicts[e], host_client->edict, flags, FALSE, pSet);
		if (add)
			++curPack->num_entities;
	}

#ifdef REHLDS_FIXES
	int attachedEntCount[MAX_CLIENTS + 1] = {};
	for (int i = curPack->num_entities - 1; i >= 0; i--)
	{
		auto &entityState = curPack->entities[i];
		if (entityState.number > MAX_CLIENTS)
		{
			if (entityState.movetype == MOVETYPE_FOLLOW)
			{
				if (entityState.aiment > 0 && entityState.aiment < g_psv.num_edicts)
				{
					if (sv_rehlds_attachedentities_playeranimationspeed_fix.string[0] == '1' &&
						entityState.aiment <= MAX_CLIENTS)
					{
						attachedEntCount[entityState.aiment]++;
					}

					// Prevent crash "Cache_UnlinkLRU: NULL link" on client-side
					// if aiment with sprite model will be to render as a studio model
					edict_t *ent = &g_psv.edicts[entityState.aiment];
					if (ent->v.modelindex >= 0 && ent->v.modelindex < MAX_MODELS
						&& (!g_psv.models[ent->v.modelindex]
						|| g_psv.models[ent->v.modelindex]->type != mod_studio))
					{
						entityState.aiment = 0;
						entityState.movetype = MOVETYPE_NONE;
					}
				}
				else
				{
					entityState.aiment = 0;
					entityState.movetype = MOVETYPE_NONE;
				}
			}

			// Prevent spam "Non-sprite set to glow!" in console on client-side
			if (entityState.rendermode == kRenderGlow
				&& (entityState.modelindex >= 0 && entityState.modelindex < MAX_MODELS)
				&& g_psv.models[entityState.modelindex]
				&& g_psv.models[entityState.modelindex]->type != mod_sprite)
			{
				entityState.rendermode = kRenderNormal;
			}
		}
		else
		{
			if (attachedEntCount[entityState.number] != 0)
			{
				// Each attached entity causes StudioProcessGait for player
				// But this will slow down normal animation predicting on client
				entityState.framerate /= (1 + attachedEntCount[entityState.number]);
			}
		}
	}
#endif

	//for REHLDS_FIXES: Entities are already in the frame's storage, no need to copy them
#ifndef REHLDS_OPT_PEDANTIC
	SV_AllocPacketEntities(frame, fullpack.num_entities);
	if (pack->num_entities)
		Q_memcpy(pack->entities, fullpack.entities, sizeof(entity_state_t) * pack->num_entities);
#endif

	SV_EmitPacketEntities(client, pack, msg);
	SV_EmitEvents(client, pack, msg);
	if (sendping)
		SV_EmitPings(client, msg);
}

void SV_CleanupEnts(void)
{
	for (int e = 1; e < g_psv.num_edicts; e++)
	{
		edict_t *ent = &g_psv.edicts[e];
		ent->v.effects &= ~(EF_NOINTERP | EF_MUZZLEFLASH);
	}
}

qboolean SV_SendClientDatagram(client_t *client)
{
	unsigned char buf[MAX_DATAGRAM];
	sizebuf_t msg;

	msg.buffername = "Client Datagram";
	msg.data = buf;
	msg.maxsize = sizeof(buf);
	msg.cursize = 0;
	msg.flags = SIZEBUF_ALLOW_OVERFLOW;

	MSG_WriteByte(&msg, svc_time);
#ifdef REHLDS_FIXES
	if (sv_rehlds_local_gametime.value != 0.0f)
	{
		MSG_WriteFloat(&msg, (float)g_GameClients[client - g_psvs.clients]->GetLocalGameTime());
	}
	else
#endif
	{
		MSG_WriteFloat(&msg, g_psv.time);
	}

	SV_WriteClientdataToMessage(client, &msg);
	SV_WriteEntitiesToClient(client, &msg);

	if (client->datagram.flags & SIZEBUF_OVERFLOWED)
	{
		Con_Printf("WARNING: datagram overflowed for %s\n", client->name);
	}
	else
	{
#ifdef REHLDS_FIXES
		if (msg.cursize + client->datagram.cursize > msg.maxsize)
			Con_DPrintf("Warning: Ignoring unreliable datagram for %s, would overflow on msg\n", client->name);
		else
			SZ_Write(&msg, client->datagram.data, client->datagram.cursize);
#else
		SZ_Write(&msg, client->datagram.data, client->datagram.cursize);
#endif
	}

	SZ_Clear(&client->datagram);

	if (msg.flags & SIZEBUF_OVERFLOWED)
	{
		Con_Printf("WARNING: msg overflowed for %s\n", client->name);
		SZ_Clear(&msg);
	}

	Netchan_Transmit(&client->netchan, msg.cursize, buf);

	return TRUE;
}

void SV_UpdateUserInfo(client_t *client)
{
#ifndef REHLDS_FIXES
	client->sendinfo = FALSE;
	client->sendinfo_time = realtime + 1.0;
#endif
	SV_ExtractFromUserinfo(client);
	SV_SendFullClientUpdateForAll(client);
#ifdef REHLDS_FIXES
	client->sendinfo = FALSE;
	client->sendinfo_time = realtime + 1.0;
#endif
}

void SV_UpdateToReliableMessages(void)
{
	int i;
	client_t *client;

	// Prepare setinfo changes and send new user messages
	for (i = 0; i < g_psvs.maxclients; i++)
	{
		client = &g_psvs.clients[i];

		if (!client->edict)
			continue;

		host_client = client;

#ifdef REHLDS_FIXES
		// skip update in this frame if would overflow
		if (client->sendinfo && client->sendinfo_time <= realtime && (1 + 1 + 4 + (int)Q_strlen(client->userinfo) + 1 + 16 + g_psv.reliable_datagram.cursize <= g_psv.reliable_datagram.maxsize))
#else // REHLDS_FIXES
		if (client->sendinfo && client->sendinfo_time <= realtime)
#endif // REHLDS_FIXES
		{
			SV_UpdateUserInfo(client);
		}

		if (!client->fakeclient && (client->active || client->connected))
		{
			if (sv_gpNewUserMsgs != NULL)
			{
				SV_SendUserReg(&client->netchan.message);
			}
		}
	}

	// Link new user messages to sent chain
	if (sv_gpNewUserMsgs != NULL)
	{
		UserMsg *pMsg = sv_gpUserMsgs;
		if (pMsg != NULL)
		{
			while (pMsg->next)
			{
				pMsg = pMsg->next;
			}
			pMsg->next = sv_gpNewUserMsgs;
		}
		else
		{
			sv_gpUserMsgs = sv_gpNewUserMsgs;
		}
		sv_gpNewUserMsgs = NULL;
	}

	if (g_psv.datagram.flags & SIZEBUF_OVERFLOWED)
	{
		Con_DPrintf("sv.datagram overflowed!\n");
		SZ_Clear(&g_psv.datagram);
	}
	if (g_psv.spectator.flags & SIZEBUF_OVERFLOWED)
	{
		Con_DPrintf("sv.spectator overflowed!\n");
		SZ_Clear(&g_psv.spectator);
	}

	// Fix for the "server failed to transmit file 'AY&SY..." bug
	// https://github.com/dreamstalker/rehlds/issues/38
#ifdef REHLDS_FIXES
	bool svReliableCompressed = false;
#endif

	// Send broadcast data
	for (i = 0; i < g_psvs.maxclients; i++)
	{
		client = &g_psvs.clients[i];

		// Fix for the "server failed to transmit file 'AY&SY..." bug
		// https://github.com/dreamstalker/rehlds/issues/38
#ifdef REHLDS_FIXES
		if (!(!client->fakeclient && (client->active || g_GameClients[i]->GetSpawnedOnce())))
			continue;

		if (!svReliableCompressed && g_psv.reliable_datagram.cursize + client->netchan.message.cursize < client->netchan.message.maxsize)
		{
			SZ_Write(&client->netchan.message, g_psv.reliable_datagram.data, g_psv.reliable_datagram.cursize);
		}
		else
		{
			Netchan_CreateFragments(TRUE, &client->netchan, &g_psv.reliable_datagram);
			svReliableCompressed = true;
		}
#else
		if (!(!client->fakeclient && client->active))
			continue;

		if (g_psv.reliable_datagram.cursize + client->netchan.message.cursize < client->netchan.message.maxsize)
		{
			SZ_Write(&client->netchan.message, g_psv.reliable_datagram.data, g_psv.reliable_datagram.cursize);
		}
		else
		{
			Netchan_CreateFragments(TRUE, &client->netchan, &g_psv.reliable_datagram);
		}
#endif

		if (g_psv.datagram.cursize + client->datagram.cursize < client->datagram.maxsize)
		{
			SZ_Write(&client->datagram, g_psv.datagram.data, g_psv.datagram.cursize);
		}
		else
		{
			Con_DPrintf("Warning:  Ignoring unreliable datagram for %s, would overflow\n", client->name);
		}

		if (client->proxy)
		{
			if (g_psv.spectator.cursize + client->datagram.cursize < client->datagram.maxsize)
			{
				SZ_Write(&client->datagram, g_psv.spectator.data, g_psv.spectator.cursize);
			}
#ifdef REHLDS_FIXES
			else
			{
				Con_DPrintf("Warning:  Ignoring spectator datagram for %s, would overflow\n", client->name);
			}
#endif
		}
	}

	SZ_Clear(&g_psv.reliable_datagram);
	SZ_Clear(&g_psv.datagram);
	SZ_Clear(&g_psv.spectator);
}

void SV_SkipUpdates(void)
{
	for (int i = 0; i < g_psvs.maxclients; i++)
	{
		client_t *client = &g_psvs.clients[i];
		if (!client->active && !client->connected && !client->spawned)
			continue;

		if (!host_client->fakeclient) //TODO: should be client, not host_client; investigation needed
			client->skip_message = TRUE;
	}
}

void SV_SendClientMessages(void)
{
	SV_UpdateToReliableMessages();

	// KTP: Hoist profiling check outside client loop (use global set in SV_Frame_Internal)
	qboolean ktp_send_prof = g_ktp_profiling_enabled;
	if (ktp_send_prof) {
		g_ktp_send_worst_client_time = 0.0;
		g_ktp_send_worst_client_slot = -1;
		g_ktp_send_client_count = 0;
	}

	// KTP: Hoist cvar reads outside the 1000Hz × maxclients client loop
	// (same pattern as the v3.22.0.916 sv_timeout hoist). These cvars only
	// change via console command, never mid-frame, so caching once per call
	// is safe and eliminates redundant struct dereferences per client.
	const float ktp_limitlocal = host_limitlocal.value;
	const float ktp_failuretime = sv_failuretime.value;

	for (int i = 0; i < g_psvs.maxclients; i++)
	{
		client_t *cl = &g_psvs.clients[i];
		host_client = cl;

		if ((!cl->active && !cl->connected && !cl->spawned) || cl->fakeclient)
			continue;

		if (cl->skip_message)
		{
			cl->skip_message = FALSE;
			continue;
		}

		if (ktp_limitlocal == 0.0f && cl->netchan.remote_address.type == NA_LOOPBACK)
			cl->send_message = TRUE;

		// KTP: no forced send during a paused frame. message.cursize stays non-zero
		// while the previous reliable is unacked, so forcing on it sent every frame.
		if (cl->active && cl->spawned && cl->fully_connected && host_frametime + realtime >= cl->next_messagetime)
			cl->send_message = TRUE;

		if (cl->netchan.message.flags & SIZEBUF_OVERFLOWED)
		{
			SZ_Clear(&cl->netchan.message);
			SZ_Clear(&cl->datagram);
			SV_BroadcastPrintf("%s overflowed\n", cl->name);
			Con_Printf("WARNING: reliable overflow for %s\n", cl->name);
			SV_DropClient(cl, FALSE, "Reliable channel overflowed");
			cl->send_message = TRUE;
			cl->netchan.cleartime = 0;
		}
		else if (cl->send_message)
		{
			if (ktp_failuretime < realtime - cl->netchan.last_received)
				cl->send_message = FALSE;
		}

		if (cl->send_message)
		{
			if (!Netchan_CanPacket(&cl->netchan))
			{
				++cl->chokecount;
				// KTP: chokecount resets on every successful send, so a boundary
				// sample reads ~0 forever; track the interval peak at the
				// increment instead. Costs nothing on the unchoked path.
				// Proxies excluded: the paired HLTV proxy's WAN link would
				// dominate and read as a player problem.
				if (ktp_send_prof && !cl->proxy && cl->chokecount > g_ktp_net_choke_peak)
					g_ktp_net_choke_peak = cl->chokecount;
				continue;
			}

			host_client->send_message = FALSE;
			cl->next_messagetime = host_frametime + cl->next_messageinterval + realtime;
			if (cl->active && cl->spawned && cl->fully_connected)
			{
				// KTP: Per-client send timing
				double ktp_cl_t0 = 0.0;
				if (ktp_send_prof) ktp_cl_t0 = Sys_FloatTime();

				SV_SendClientDatagram(cl);

				if (ktp_send_prof) {
					double elapsed = Sys_FloatTime() - ktp_cl_t0;
					g_ktp_send_client_count++;
					// One datagram per call — SV_SendClientDatagram always reaches
					// Netchan_Transmit. The else branch below is a keepalive for a
					// client not yet receiving entity updates, so it is not one.
					KTP_NetSampleUpdate(i, cl->proxy);
					KTP_NetSampleSend(i, cl->proxy, realtime);
					if (elapsed > g_ktp_send_worst_client_time) {
						g_ktp_send_worst_client_time = elapsed;
						g_ktp_send_worst_client_slot = i;
					}
				}
			}
			else
			{
				// A gap across a map load or reconnect is not send spacing.
				KTP_NetSendForget(i);
				Netchan_Transmit(&cl->netchan, 0, NULL);
			}
		}
	}
	// KTP: Roll this frame's worst client into the interval peak. One compare per
	// frame, and it captures the peak frame's own client count rather than a
	// separate maximum.
	if (ktp_send_prof && g_ktp_send_worst_client_time > g_ktp_send_worst_time_peak) {
		g_ktp_send_worst_time_peak = g_ktp_send_worst_client_time;
		g_ktp_send_worst_slot_peak = g_ktp_send_worst_client_slot;
		g_ktp_send_count_peak = g_ktp_send_client_count;
	}
	SV_CleanupEnts();
}

void SV_ExtractFromUserinfo(client_t *cl)
{
	const char *val;
	int i;
	char newname[MAX_NAME];
	char *userinfo = cl->userinfo;

	val = Info_ValueForKey(userinfo, "name");
#ifdef REHLDS_FIXES
	SV_ReplaceSpecialCharactersInName(newname, val);
#else // REHLDS_FIXES
	Q_strncpy(newname, val, sizeof(newname) - 1);
	newname[sizeof(newname) - 1] = '\0';

	for (char *p = newname; *p; p++)
	{
		if (*p == '%'
			|| *p == '&'
			)
			*p = ' ';
	}

	// Fix name to not start with '#', so it will not resemble userid
	for (char *p = newname; *p == '#'; p++) *p = ' ';
#endif // REHLDS_FIXES

#ifdef REHLDS_FIXES
	Q_StripUnprintableAndSpace(newname);
#else // REHLDS_FIXES
	TrimSpace(newname, newname);
#endif // REHLDS_FIXES

	if (!Q_UnicodeValidate(newname))
	{
		Q_UnicodeRepair(newname);
	}

#ifdef REHLDS_FIXES
	if (newname[0] == '\0' || !Q_stricmp(newname, "console") || Q_strstr(newname, "..") != NULL)
#else
	if (newname[0] == '\0' || !Q_stricmp(newname, "console"))
#endif // REHLDS_FIXES
	{
		Info_SetValueForKey(userinfo, "name", "unnamed", MAX_INFO_STRING);
	}
	else if (Q_strcmp(val, newname))
	{
		Info_SetValueForKey(userinfo, "name", newname, MAX_INFO_STRING);
	}

	// Check for duplicate names
	SV_CheckForDuplicateNames(userinfo, TRUE, cl - g_psvs.clients);

	// KTP: dispatch ClientUserInfoChanged to the game DLL — through the hookchain
	// when enabled, directly when not. Exactly ONE of these runs.
	//
	// This is an if/else on purpose and it must stay one. The chain's terminal
	// (SV_ClientUserInfoChanged_internal) calls pfnClientUserInfoChanged itself,
	// and callChain runs the terminal even with zero hooks registered — so calling
	// SV_CallClientUserInfoChanged() *alongside* the direct call would dispatch the
	// name change to the game DLL twice per userinfo update. Never reintroduce the
	// direct call as a second statement.
	if (ktp_userinfo_hook.value != 0.0f)
		SV_CallClientUserInfoChanged(cl);
	else
		gEntityInterface.pfnClientUserInfoChanged(cl->edict, cl->userinfo);

	val = Info_ValueForKey(userinfo, "name");
	Q_strncpy(cl->name, val, sizeof(cl->name) - 1);
	cl->name[sizeof(cl->name) - 1] = '\0';

	ISteamGameServer_BUpdateUserData(cl->network_userid.m_SteamID, cl->name, 0);

	val = Info_ValueForKey(userinfo, "rate");
	if (val[0] != '\0')
	{
		i = Q_atoi(val);
		cl->netchan.rate = Q_clamp(float(i), MIN_RATE, MAX_RATE);
	}

	val = Info_ValueForKey(userinfo, "topcolor");
	if (val[0] != '\0')
		cl->topcolor = Q_atoi(val);
	else
		Con_DPrintf("topcolor unchanged for %s\n", cl->name);

	val = Info_ValueForKey(userinfo, "bottomcolor");
	if (val[0] != '\0')
		cl->bottomcolor = Q_atoi(val);
	else
		Con_DPrintf("bottomcolor unchanged for %s\n", cl->name);

	val = Info_ValueForKey(userinfo, "cl_updaterate");
	if (val[0] != '\0')
	{
		i = Q_atoi(val);
		if (i >= 10)
			cl->next_messageinterval = 1.0 / i;
		else
			cl->next_messageinterval = 0.1;
	}

	val = Info_ValueForKey(userinfo, "cl_lw");
	cl->lw = val[0] != '\0' ? Q_atoi(val) != 0 : 0;

	val = Info_ValueForKey(userinfo, "cl_lc");
	cl->lc = val[0] != '\0' ? Q_atoi(val) != 0 : 0;

	val = Info_ValueForKey(userinfo, "*hltv");
	cl->proxy = val[0] != '\0' ? Q_atoi(val) == TYPE_PROXY : 0;

	SV_CheckUpdateRate(&cl->next_messageinterval);
	SV_CheckRate(cl);
}

int SV_ModelIndex(const char *name)
{
	if (!name || !name[0])
		return 0;

#ifdef REHLDS_OPT_PEDANTIC
	auto node = g_rehlds_sv.modelsMap.get(name);
	if (node) {
		return node->val;
	}
#else
	for (int i = 0; i < MAX_MODELS; i++)
	{
		if (!g_psv.model_precache[i])
			break;

		if (!Q_stricmp(g_psv.model_precache[i], name))
			return i;
	};
#endif

	Sys_Error("%s: SV_ModelIndex: model %s not precached", __func__, name);
}

void EXT_FUNC SV_AddResource_hook(resourcetype_t type, const char *name, int size, unsigned char flags, int index)
{
	SV_AddResource_internal(type, name, size, flags, index);
}

void EXT_FUNC SV_AddResource(resourcetype_t type, const char *name, int size, unsigned char flags, int index)
{
	g_RehldsHookchains.m_SV_AddResource.callChain(SV_AddResource_hook, type, name, size, flags, index);
}

void SV_AddResource_internal(resourcetype_t type, const char *name, int size, unsigned char flags, int index)
{
	resource_t *r;
#ifdef REHLDS_FIXES
	if (g_psv.num_resources >= ARRAYSIZE(g_rehlds_sv.resources))
#else
	if (g_psv.num_resources >= MAX_RESOURCE_LIST)
#endif
	{
		Sys_Error("%s: Too many resources on server.", __func__);
	}

#ifdef REHLDS_FIXES
	r = &g_rehlds_sv.resources[g_psv.num_resources++];
	Q_memset(r, 0, sizeof(*r));
#else
	r = &g_psv.resourcelist[g_psv.num_resources++];
#endif

	r->type = type;
	r->ucFlags = flags;
	r->nDownloadSize = size;
	r->nIndex = index;

	Q_strlcpy(r->szFileName, name);
}

size_t SV_CountResourceByType(resourcetype_t type, resource_t **pResourceList, size_t nListMax, size_t *nWidthFileNameMax)
{
	if (type < t_sound || type >= rt_max)
		return 0;

	if (pResourceList && nListMax <= 0)
		return 0;

	resource_t *r;
#ifdef REHLDS_FIXES
	r = &g_rehlds_sv.resources[0];
#else
	r = &g_psv.resourcelist[0];
#endif

	size_t nCount = 0;
	for (int i = 0; i < g_psv.num_resources; i++, r++)
	{
		if (r->type != type)
			continue;

		if (pResourceList)
			pResourceList[nCount] = r;

		if (nWidthFileNameMax)
			*nWidthFileNameMax = Q_max(*nWidthFileNameMax, Q_strlen(r->szFileName));

		if (++nCount >= nListMax && nListMax > 0)
			break;
	}

	return nCount;
}

#ifdef REHLDS_FIXES
bool PrecacheSky()
{
	// TODO: what to do if these files only on fastdl? add cvar onlytga?
	if (FS_FileExists(va("gfx/env/%sbk.tga", sv_skyname.string)))
	{
		PF_precache_generic_I(va("gfx/env/%sbk.tga", sv_skyname.string));
		PF_precache_generic_I(va("gfx/env/%sdn.tga", sv_skyname.string));
		PF_precache_generic_I(va("gfx/env/%sft.tga", sv_skyname.string));
		PF_precache_generic_I(va("gfx/env/%slf.tga", sv_skyname.string));
		PF_precache_generic_I(va("gfx/env/%srt.tga", sv_skyname.string));
		PF_precache_generic_I(va("gfx/env/%sup.tga", sv_skyname.string));

		return true;
	}
	else if (FS_FileExists(va("gfx/env/%sbk.bmp", sv_skyname.string)))
	{
		PF_precache_generic_I(va("gfx/env/%sbk.bmp", sv_skyname.string));
		PF_precache_generic_I(va("gfx/env/%sdn.bmp", sv_skyname.string));
		PF_precache_generic_I(va("gfx/env/%sft.bmp", sv_skyname.string));
		PF_precache_generic_I(va("gfx/env/%slf.bmp", sv_skyname.string));
		PF_precache_generic_I(va("gfx/env/%srt.bmp", sv_skyname.string));
		PF_precache_generic_I(va("gfx/env/%sup.bmp", sv_skyname.string));

		return true;
	}

	return false;
}

void PrecacheMapSpecifiedResources()
{
	if (sv_skyname.string[0] == '\0' || !PrecacheSky())
	{
		Cvar_Set(sv_skyname.name, "desert");
		PrecacheSky();
	}

	// TODO: or this is not-engine and this better do by gamedll or .res?
	if (FS_FileExists(va("overviews/%s.txt", g_psv.name)))
	{
		PF_precache_generic_I(va("overviews/%s.txt", g_psv.name));
		// TODO: what about .tga?
		PF_precache_generic_I(va("overviews/%s.bmp", g_psv.name));
	}

	// TODO: or this is not-engine and this better do by gamedll or .res?
	if (FS_FileExists(va("maps/%s.txt", g_psv.name)))
		PF_precache_generic_I(va("maps/%s.txt", g_psv.name));

	char *detailTextureInfoFileName = va("maps/%s_detail.txt", g_psv.name);
	if (FS_FileExists(detailTextureInfoFileName))
	{
		PF_precache_generic_I(detailTextureInfoFileName);

		char *buffer = (char *)COM_LoadFileForMe(detailTextureInfoFileName, nullptr);
		char *pos = buffer;
		while (true)
		{
			// Get texture name
			pos = COM_Parse(pos);

			if (com_token[0] == '\0')
				break;

			// Skip '{' in texture name (COM_Parse read one symbol '{' as full token)
			if (com_token[0] == '{')
				pos = COM_Parse(pos);

			// Get detail texture filename
			pos = COM_Parse(pos);

			char *detailTextureFileName = va("gfx/%s.tga", com_token);
			if (FS_FileExists(detailTextureFileName))
				PF_precache_generic_I(detailTextureFileName);
			else
				Con_Printf("WARNING: detail texture '%s' for map '%s' not found!\n", detailTextureFileName, g_psv.name);

			// Skip hscale and vscale
			pos = COM_Parse(pos);
			pos = COM_Parse(pos);
		}

		COM_FreeFile(buffer);
	}
}
#endif // REHLDS_FIXES

void SV_CreateGenericResources(void)
{
	char filename[MAX_PATH];
	char *buffer;
	char *data;

	COM_StripExtension(g_psv.modelname, filename);
	COM_DefaultExtension(filename, ".res");
	COM_FixSlashes(filename);

	buffer = (char *)COM_LoadFile(filename, 5, NULL);
	if (buffer == NULL)
		return;

	// skip bytes BOM signature
	if ((byte)buffer[0] == 0xEFu && (byte)buffer[1] == 0xBBu && (byte)buffer[2] == 0xBFu)
		data = &buffer[3];
	else
		data = buffer;

	Con_DPrintf("Precaching from %s\n", filename);
	Con_DPrintf("----------------------------------\n");
	g_psv.num_generic_names = 0;

	while (1)
	{
		data = COM_Parse(data);
		if (Q_strlen(com_token) <= 0)
			break;
#ifdef REHLDS_FIXES
		char *com_token_extension = Q_strrchr(com_token, '.');
		bool successful = false;
#endif

		if (Q_strstr(com_token, ".."))
			Con_Printf("Can't precache resource with invalid relative path %s\n", com_token);
		else if (Q_strstr(com_token, ":"))
			Con_Printf("Can't precache resource with absolute path %s\n", com_token);
		else if (Q_strstr(com_token, "\\"))
			Con_Printf("Can't precache resource with invalid relative path %s\n", com_token);
#ifdef REHLDS_FIXES
		else if(com_token_extension)
		{
			if (Q_strcmp(com_token_extension, ".cfg") == 0)
				Con_Printf("Can't precache .cfg files:  %s\n", com_token);
			else if (Q_strcmp(com_token_extension, ".lst") == 0)
				Con_Printf("Can't precache .lst files:  %s\n", com_token);
			else if (Q_strcmp(com_token_extension, ".exe") == 0)
				Con_Printf("Can't precache .exe files:  %s\n", com_token);
			else if (Q_strcmp(com_token_extension, ".vbs") == 0)
				Con_Printf("Can't precache .vbs files:  %s\n", com_token);
			else if (Q_strcmp(com_token_extension, ".com") == 0)
				Con_Printf("Can't precache .com files:  %s\n", com_token);
			else if (Q_strcmp(com_token_extension, ".bat") == 0)
				Con_Printf("Can't precache .bat files:  %s\n", com_token);
			else if (Q_strcmp(com_token_extension, ".dll") == 0)
				Con_Printf("Can't precache .dll files:  %s\n", com_token);
			else
				successful = true;

		}
		else
			successful = true;

		if(successful)
#else
		else if (Q_strstr(com_token, ".cfg"))
			Con_Printf("Can't precache .cfg files:  %s\n", com_token);
		else if (Q_strstr(com_token, ".lst"))
			Con_Printf("Can't precache .lst files:  %s\n", com_token);
		else if (Q_strstr(com_token, ".exe"))
			Con_Printf("Can't precache .exe files:  %s\n", com_token);
		else if (Q_strstr(com_token, ".vbs"))
			Con_Printf("Can't precache .vbs files:  %s\n", com_token);
		else if (Q_strstr(com_token, ".com"))
			Con_Printf("Can't precache .com files:  %s\n", com_token);
		else if (Q_strstr(com_token, ".bat"))
			Con_Printf("Can't precache .bat files:  %s\n", com_token);
		else if (Q_strstr(com_token, ".dll"))
			Con_Printf("Can't precache .dll files:  %s\n", com_token);
		else
#endif
		{
			// In fixed version of PrecacheGeneric we don't need local copy
#ifdef REHLDS_FIXES
			PF_precache_generic_I(com_token);
			Con_DPrintf("  %s\n", com_token);
			g_psv.num_generic_names++;
#else // REHLDS_FIXES
			Q_strncpy(g_psv.generic_precache_names[g_psv.num_generic_names], com_token, sizeof(g_psv.generic_precache_names[g_psv.num_generic_names]) - 1);
			g_psv.generic_precache_names[g_psv.num_generic_names][sizeof(g_psv.generic_precache_names[g_psv.num_generic_names]) - 1] = 0;
			PF_precache_generic_I(g_psv.generic_precache_names[g_psv.num_generic_names]);
			Con_DPrintf("  %s\n", g_psv.generic_precache_names[g_psv.num_generic_names++]);
#endif // REHLDS_FIXES
		}
	}
	Con_DPrintf("----------------------------------\n");
	COM_FreeFile(buffer);
}

void SV_CreateResourceList(void)
{
	char const ** s;
	int ffirstsent = 0;
	int i;
	int nSize;
	event_t *ep;

	g_psv.num_resources = 0;

#ifdef REHLDS_FIXES
	// Generic resources can be indexed from 0, because client ignores resourceIndex for generic resources
	for (size_t i = 0; i < g_rehlds_sv.precachedGenericResourceCount; i++)
	{
		if (g_psvs.maxclients > 1)
			nSize = FS_FileSize(g_rehlds_sv.precachedGenericResourceNames[i]);
		else
			nSize = 0;

		SV_AddResource(t_generic, g_rehlds_sv.precachedGenericResourceNames[i], nSize, RES_FATALIFMISSING, i);
	}
#else // REHLDS_FIXES
#ifdef REHLDS_CHECKS
	for (i = 1, s = &g_psv.generic_precache[1]; i < MAX_GENERIC && *s != NULL; i++, s++)
#else // REHLDS_CHECKS
	for (i = 1, s = &g_psv.generic_precache[1]; *s != NULL; i++, s++)
#endif // REHLDS_CHECKS
	{
		if (g_psvs.maxclients > 1)
			nSize = FS_FileSize(*s);
		else
			nSize = 0;

		SV_AddResource(t_generic, *s, nSize, RES_FATALIFMISSING, i);
	}
#endif // REHLDS_FIXES

#ifdef REHLDS_CHECKS
	for (i = 1, s = &g_psv.sound_precache[1]; i < MAX_SOUNDS && *s != NULL; i++, s++)
#else // REHLDS_CHECKS
	for (i = 1, s = &g_psv.sound_precache[1]; *s != NULL; i++, s++)
#endif // REHLDS_CHECKS
	{
		if (**s == '!')
		{
			if (!ffirstsent)
			{
				ffirstsent = 1;
				SV_AddResource(t_sound, "!", 0, RES_FATALIFMISSING, i);
			}
		}
		else
		{
			nSize = 0;
			if (g_psvs.maxclients > 1)
				nSize = FS_FileSize(va("sound/%s", *s));
			SV_AddResource(t_sound, *s, nSize, 0, i);
		}
	}
#ifdef REHLDS_CHECKS
	for (i = 1, s = &g_psv.model_precache[1]; i < MAX_MODELS && *s != NULL; i++, s++)
#else // REHLDS_CHECKS
	for (i = 1, s = &g_psv.model_precache[1]; *s != NULL; i++, s++)
#endif // REHLDS_CHECKS
	{
		if (g_psvs.maxclients > 1 && **s != '*')
			nSize = FS_FileSize(*s);
		else
			nSize = 0;

		SV_AddResource(t_model, *s, nSize, g_psv.model_precache_flags[i], i);
	}
	for (i = 0; i < sv_decalnamecount; i++)
		SV_AddResource(t_decal, sv_decalnames[i].name, Draw_DecalSize(i), 0, i);

	for (i = 1; i < MAX_EVENTS; i++)
	{
		ep = &g_psv.event_precache[i];
		if (!ep->filename)
			break;

		SV_AddResource(t_eventscript, (char *)ep->filename, ep->filesize, RES_FATALIFMISSING, i);
	}
}

void SV_ClearCaches(void)
{
	int i;
	event_t *ep;
	for (i = 1; i < MAX_EVENTS; i++)
	{
		ep = &g_psv.event_precache[i];
		if (ep->filename == NULL)
			break;

		ep->filename = NULL;
		if (ep->pszScript)
			Mem_Free((void *)ep->pszScript);
		ep->pszScript = NULL;
	}
}

// Sends customizations from all active players to the current player.
void SV_PropagateCustomizations(void)
{
	client_t *pHost;
	customization_t *pCust;
	resource_t *pResource;
	int i;

	// For each active player
	for (i = 0, pHost = g_psvs.clients; i < g_psvs.maxclients; i++, pHost++)
	{
		if (pHost->fakeclient)
			continue;

		if (!pHost->active && !pHost->spawned)
			continue;

		// Send each customization to current player
		pCust = pHost->customdata.pNext;
		while (pCust != NULL)
		{
			if (pCust->bInUse)
			{
				pResource = &pCust->resource;

#ifdef REHLDS_FIXES
				// skip logos if sv_send_logos is 0
				if ((pResource->ucFlags & RES_CUSTOM) && !sv_send_logos.value)
				{
					pCust = pCust->pNext;
					continue;
				}
#endif

				MSG_WriteByte(&host_client->netchan.message, svc_customization);
				MSG_WriteByte(&host_client->netchan.message, i);
				MSG_WriteByte(&host_client->netchan.message, pResource->type);
				MSG_WriteString(&host_client->netchan.message, pResource->szFileName);
				MSG_WriteShort(&host_client->netchan.message, pResource->nIndex);
				MSG_WriteLong(&host_client->netchan.message, pResource->nDownloadSize);
				MSG_WriteByte(&host_client->netchan.message, pResource->ucFlags);
				if (pResource->ucFlags & RES_CUSTOM)
				{
					SZ_Write(&host_client->netchan.message, pResource->rgucMD5_hash, sizeof(pResource->rgucMD5_hash));
				}
			}

			pCust = pCust->pNext;
		}
	}
}

void SV_WriteVoiceCodec(sizebuf_t *pBuf)
{
	g_RehldsHookchains.m_SV_WriteVoiceCodec.callChain(SV_WriteVoiceCodec_internal, pBuf);
}

void EXT_FUNC SV_WriteVoiceCodec_internal(sizebuf_t *pBuf)
{
	MSG_WriteByte(pBuf, svc_voiceinit);
	MSG_WriteString(pBuf, "");
	MSG_WriteByte(pBuf, 0);
}

void SV_CreateBaseline(void)
{
	edict_t *svent;
	int entnum;
	qboolean player;
	qboolean custom;
	entity_state_t nullstate;
	delta_t *pDelta;

	g_psv.instance_baselines = &g_sv_instance_baselines;
	Q_memset(&nullstate, 0, sizeof(entity_state_t));
	SV_FindModelNumbers();

	for (entnum = 0; entnum < g_psv.num_edicts; entnum++)
	{
		svent = &g_psv.edicts[entnum];
		if (!svent->free)
		{
			if (g_psvs.maxclients >= entnum || svent->v.modelindex)
			{
				player = SV_IsPlayerIndex(entnum);
				g_psv.baselines[entnum].number = entnum;

				// set entity type
				if (svent->v.flags & FL_CUSTOMENTITY)
					g_psv.baselines[entnum].entityType = ENTITY_BEAM;
				else
					g_psv.baselines[entnum].entityType = ENTITY_NORMAL;

				/*
				* Interface between engine and gamedll has a flaw which can lead to inconsistent behavior when passing arguments of type vec3_t to gamedll
				* Consider function func(vec3_t v) defined in gamedll. vec3_t defined in gamedll as a class (not array), therefore it's expected that all vector components (12 bytes) will be written in the stack,
				* i.e. the function signature may be represented as func(float v_0, float v_1, float v_2).
				* In the engine, on the other hand, vec3_t is an array of vec_t (vec_t[3]). C/C++ compiler treats arguments of array type as pointers to array's first element, thus, on attempt to
				* invoke gamedll's func(vec3_t v) from engine, only pointer to first vector's element will be passed in stack, while gamedll expects all 3 vector elements.
				* This inconsistency in the interface between gamedll and engine leads to exposure of some data from stack of caller function to vector's elements in gamedll, which, in turn,
				* leads to inconsistent behavior (since stack data may contain pointers) across different systems.
				*/
				/*
				* This is true in theory, but in reality things might differs. In Valve's Linux all builds hl.so (and cs.so) expects pointers instead of array elements.
				* This looks like a flaw in the compilers or some option, because code specifies to pass a class object which should be passed by a value in that case.
				* And this is correctly happen in MSVC, ICC and modern GCC.
				* Also, there often will be a metamod in between that is designed to get and pass pointers.
				* So, we have no choice but to pass data but reference so functions that expects references don't crash on dereference
				* and append some fake data for the cases when called function will be the one that expects pass by value.
				*/
				/*
				* If you are the mod author, you can correctly receive the data by changing CreateBaseline signature:
				* vec3_t player_mins, vec3_t player_maxs
				* into
				* vec3_t& player_mins, vec3_t& player_maxs
				* so after macro expantion it will be the class passed by reference.
				*/
				/*
				* This function call emulates swds.dll behavior, i.e. it sends the same garbage when invoking CreateBaseline as swds.dll does.
				* This is required since not emulating this behavior will break rehlds test demos.
				*/
				typedef void CreateBaseline_t(int player_, int eindex_, struct entity_state_s *baseline_, struct edict_s *entity_, int playermodelindex_, vec3_t player_mins_, vec3_t player_maxs_, int dummy1, int dummy2, int dummy3, int dummy4);
				((CreateBaseline_t*)gEntityInterface.pfnCreateBaseline)(player, entnum, &(g_psv.baselines[entnum]), svent, sv_playermodel, player_mins[0], player_maxs[0], 0, 0, 1, 0);

				sv_lastnum = entnum;
			}
		}
	}
	gEntityInterface.pfnCreateInstancedBaselines();
	MSG_WriteByte(&g_psv.signon, svc_spawnbaseline);
	MSG_StartBitWriting(&g_psv.signon);
	for (entnum = 0; entnum < g_psv.num_edicts; entnum++)
	{
		svent = &g_psv.edicts[entnum];
		if (!svent->free && (g_psvs.maxclients >= entnum || svent->v.modelindex))
		{
			MSG_WriteBits(entnum, 11);
			MSG_WriteBits(g_psv.baselines[entnum].entityType, 2);
			custom = ~g_psv.baselines[entnum].entityType & ENTITY_NORMAL;
			if (custom)
				pDelta = g_pcustomentitydelta;
			else
			{
				pDelta = g_pplayerdelta;
				if (!SV_IsPlayerIndex(entnum))
					pDelta = g_pentitydelta;
			}

			DELTA_WriteDelta((byte *)&nullstate, (byte *)&(g_psv.baselines[entnum]), TRUE, pDelta, NULL);
		}
	}

	MSG_WriteBits(0xFFFF, 16);
	MSG_WriteBits(g_psv.instance_baselines->number, 6);
	for (entnum = 0; entnum < g_psv.instance_baselines->number; entnum++)
		DELTA_WriteDelta((byte *)&nullstate, (byte *)&(g_psv.instance_baselines->baseline[entnum]), TRUE, g_pentitydelta, NULL);

	MSG_EndBitWriting(&g_psv.signon);
}

void SV_BroadcastCommand(char *fmt, ...)
{
	va_list argptr;
	char string[1024];
	char data[128];
	sizebuf_t msg;

	if (!g_psv.active)
		return;

	va_start(argptr, fmt);
	msg.data = (byte *)data;
	msg.buffername = "Broadcast Command";
	msg.cursize = 0;
	msg.maxsize = sizeof(data);
	msg.flags = SIZEBUF_ALLOW_OVERFLOW;

	Q_vsnprintf(string, sizeof(string), fmt, argptr);
	va_end(argptr);

	MSG_WriteByte(&msg, svc_stufftext);
	MSG_WriteString(&msg, string);
	if (msg.flags & SIZEBUF_OVERFLOWED)
		Sys_Error("%s: Overflowed on %s, %i is max size\n", __func__, string, msg.maxsize);

	for (int i = 0; i < g_psvs.maxclients; ++i)
	{
		client_t *cl = &g_psvs.clients[i];
		if (cl->active || cl->connected || (cl->spawned && !cl->fakeclient))
		{
			SZ_Write(&cl->netchan.message, msg.data, msg.cursize);
		}
	}
}

void SV_BuildReconnect(sizebuf_t *msg)
{
	MSG_WriteByte(msg, svc_stufftext);
	MSG_WriteString(msg, "reconnect\n");
}

NOXREF void SV_ReconnectAllClients(void)
{
	NOXREFCHECK;
	int i;
	char message[34];
	Q_snprintf(message, sizeof(message), "Server updating Security Module.\n");

	for (i = 0; i < g_psvs.maxclients; i++)
	{
		client_t *client = &g_psvs.clients[i];

		if ((client->active || client->connected) && !client->fakeclient)
		{
			Netchan_Clear(&client->netchan);

			MSG_WriteByte(&client->netchan.message, svc_print);
			MSG_WriteString(&client->netchan.message, message);

			MSG_WriteByte(&client->netchan.message, svc_stufftext);
			MSG_WriteString(&client->netchan.message, "retry\n");

			SV_DropClient(client, FALSE, message);
		}
	}
}

void SetCStrikeFlags(void)
{
	if (g_eGameType == GT_Unitialized)
	{
		if (!Q_stricmp(com_gamedir, "valve"))
		{
			g_eGameType = GT_HL1;
		}
		else if (!Q_stricmp(com_gamedir, "cstrike") || !Q_stricmp(com_gamedir, "cstrike_beta"))
		{
			g_eGameType = GT_CStrike;
		}
		else if (!Q_stricmp(com_gamedir, "czero"))
		{
			g_eGameType = GT_CZero;
		}
		else if (!Q_stricmp(com_gamedir, "czeror"))
		{
			g_eGameType = GT_CZeroRitual;
		}
		else if (!Q_stricmp(com_gamedir, "terror"))
		{
			g_eGameType = GT_TerrorStrike;
		}
		else if (!Q_stricmp(com_gamedir, "tfc"))
		{
			g_eGameType = GT_TFC;
		}
	}
}

#ifdef REHLDS_FIXES
void PrecacheModelTexture(const char *s, studiohdr_t *pStudioHeader)
{
	if (pStudioHeader->textureindex)
		return;

	size_t modelNameLength = Q_strlen(s);
	if (modelNameLength > MAX_QPATH - 2)
		return;

	char textureModelName[MAX_QPATH];
	Q_strcpy(textureModelName, s);

	size_t modelExtensionLength = sizeof(".mdl") - 1;
	char *modelExtension = &textureModelName[modelNameLength - modelExtensionLength];
	Q_strcpy(modelExtension, "T.mdl");

#ifndef _WIN32
	if (!FS_FileExists(textureModelName))
		modelExtension[0] = 't';
#endif

	// Use generic, because model max count is 512...
	PF_precache_generic_I(textureModelName);
}

void PrecacheModelSeqGroups(studiohdr_t *pStudioHeader)
{
	// 0 seqgroup is reserved for sequences in this model
	if (pStudioHeader->numseqgroups <= 1)
		return;

	mstudioseqgroup_t *pSeqGroup = (mstudioseqgroup_t *)((uint8_t *)pStudioHeader + pStudioHeader->seqgroupindex);
	for (int i = 1; i < pStudioHeader->numseqgroups; i++)
	{
		if (pSeqGroup[i].name[0] == '\0')
			continue;

		char seqGroupName[MAX_QPATH];
		Q_strcpy(seqGroupName, pSeqGroup[i].name);

		ForwardSlashes(seqGroupName);
		PF_precache_generic_I(seqGroupName);
	}
}

void PrecacheModelSounds(studiohdr_t *pStudioHeader)
{
	mstudioseqdesc_t *pSeqDesc = (mstudioseqdesc_t *)((uintptr_t)pStudioHeader + pStudioHeader->seqindex);
	for (int index = 0; index < pStudioHeader->numseq; index++)
	{
		mstudioevent_t *pEvent = (mstudioevent_t *)((uintptr_t)pStudioHeader + pSeqDesc[index].eventindex);
		for (int i = 0; i < pSeqDesc[index].numevents; i++)
		{
			if (pEvent[i].event != 5004)
				continue;
			if (pEvent[i].options[0] == '\0')
				continue;

			PF_precache_generic_I(va("sound/%s", pEvent[i].options));
		}
	}
}

void PrecacheModelSpecifiedFiles()
{
	const char **s = &g_psv.model_precache[1];
	for (size_t i = 1; i < ARRAYSIZE(g_psv.model_precache) && *s && g_psv.models[i]; i++, s++)
	{
		if (g_psv.models[i]->type != mod_studio)
			continue;

		studiohdr_t *pStudioHeader = (studiohdr_t *)Mod_Extradata(g_psv.models[i]);

		PrecacheModelTexture(*s, pStudioHeader);
		PrecacheModelSeqGroups(pStudioHeader);
		if (sv_auto_precache_sounds_in_models.value)
			PrecacheModelSounds(pStudioHeader);
	}
}
#endif

#ifdef REHLDS_FIXES
void MoveCheckedResourcesToFirstPositions()
{
	resource_t *pResources = g_rehlds_sv.resources;
	size_t j = 0;
	for (size_t i = 0; i < (size_t)g_psv.num_resources; i++)
	{
		if (!(pResources[i].ucFlags & RES_CHECKFILE))
			continue;
		if (i == j)
		{
			j++;
			continue;
		}

		resource_t temp = pResources[i];
		pResources[i] = pResources[j];
		pResources[j] = temp;
		j++;
	}
}
#endif // REHLDS_FIXES

void SV_ActivateServer(int runPhysics)
{
	g_RehldsHookchains.m_SV_ActivateServer.callChain(SV_ActivateServer_internal, runPhysics);
}

void EXT_FUNC SV_ActivateServer_internal(int runPhysics)
{
	int i;
	unsigned char data[NET_MAX_PAYLOAD];
	sizebuf_t msg;
	client_t *cl;
	UserMsg *pTemp;
	char szCommand[256];

	Q_memset(&msg, 0, sizeof(sizebuf_t));
	msg.buffername = "Activate Server";
	msg.data = data;
	msg.maxsize = sizeof(data);
	msg.cursize = 0;
	msg.flags = SIZEBUF_CHECK_OVERFLOW;

#ifndef REHLDS_FIXES
	SetCStrikeFlags();
#endif
	Cvar_Set("sv_newunit", "0");

	ContinueLoadingProgressBar("Server", 8, 0.0f);
	gEntityInterface.pfnServerActivate(g_psv.edicts, g_psv.num_edicts, g_psvs.maxclients);
	Steam_Activate();
	ContinueLoadingProgressBar("Server", 9, 0.0f);
#ifdef REHLDS_FIXES
	// Precache after all models and sounds is precached, because we use PrecacheGeneric, which checks is that resource already precached as model or sound
	PrecacheModelSpecifiedFiles();
#endif
	SV_CreateGenericResources();
#ifdef REHLDS_FIXES
	PrecacheMapSpecifiedResources();
#endif
	g_psv.active = TRUE;
	g_psv.state = ss_active;
	ContinueLoadingProgressBar("Server", 10, 0.0f);

	if (!runPhysics)
	{
		host_frametime = 0.001;
		SV_Physics();
	}
	else
	{
		if (g_psvs.maxclients <= 1)
		{
			host_frametime = 0.1;
			SV_Physics();
			SV_Physics();
		}
		else
		{
			host_frametime = 0.8;
			for (i = 0; i < 16; i++)
				SV_Physics();
		}
	}
	SV_CreateBaseline();
	SV_CreateResourceList();
	g_psv.num_consistency = SV_TransferConsistencyInfo();
#ifdef REHLDS_FIXES
	MoveCheckedResourcesToFirstPositions();
#endif // REHLDS_FIXES
	for (i = 0, cl = g_psvs.clients; i < g_psvs.maxclients; cl++, i++)
	{
		if (!cl->fakeclient && (cl->active || cl->connected))
		{
			Netchan_Clear(&cl->netchan);
			if (g_psvs.maxclients > 1)
			{
				SV_BuildReconnect(&cl->netchan.message);
				Netchan_Transmit(&cl->netchan, 0, NULL);
			}
			else
				SV_SendServerinfo(&msg, cl);

			if (sv_gpUserMsgs)
			{
				pTemp = sv_gpNewUserMsgs;
				sv_gpNewUserMsgs = sv_gpUserMsgs;
				SV_SendUserReg(&msg);
				sv_gpNewUserMsgs = pTemp;
			}
			cl->hasusrmsgs = TRUE;
			Netchan_CreateFragments(TRUE, &cl->netchan, &msg);
			Netchan_FragSend(&cl->netchan);
			SZ_Clear(&msg);
		}
	}
	HPAK_FlushHostQueue();
	if (g_psvs.maxclients <= 1)
		Con_DPrintf("Game Started\n");
	else
		Con_DPrintf("%i player server started\n",g_psvs.maxclients);
	Log_Printf("Started map \"%s\" (CRC \"%i\")\n", g_psv.name, g_psv.worldmapCRC);

	if (mapchangecfgfile.string && *mapchangecfgfile.string)
	{
		AlertMessage(at_console, "Executing map change config file\n");
		Q_snprintf(szCommand, sizeof(szCommand), "exec %s\n", mapchangecfgfile.string);
		Cbuf_AddText(szCommand);
	}

#ifdef REHLDS_FIXES
	Info_SetFieldsToTransmit();
#endif
}

void SV_ServerShutdown(void)
{
	Steam_NotifyOfLevelChange();
	gGlobalVariables.time = g_psv.time;

	if (g_psvs.dll_initialized)
	{
		if (g_psv.active)
			gEntityInterface.pfnServerDeactivate();
	}
}

int SV_SpawnServer(qboolean bIsDemo, char *server, char *startspot)
{
	client_t *cl;
	edict_t *ent;
	int i;
	char *pszhost;
	char oldname[64];

	if (g_psv.active)
	{
		cl = g_psvs.clients;
		for (i = 0; i < g_psvs.maxclients; i++, cl++)
		{
			if (cl->active || cl->spawned || cl->connected)
			{
				ent = cl->edict;
				if (ent == NULL || ent->free)
					continue;

				if (ent->pvPrivateData)
					gEntityInterface.pfnClientDisconnect(ent);
				else
					Con_Printf("Skipping reconnect on %s, no pvPrivateData\n", cl->name);
			}
		}
	}
	if (g_bOutOfDateRestart)
	{
		g_bOutOfDateRestart = FALSE;
		Cmd_ExecuteString("quit\n", src_command);
	}

	Log_Open();
	Log_Printf("Loading map \"%s\"\n", server);
	Log_PrintServerVars();
	NET_Config((qboolean)(g_psvs.maxclients > 1));

	// KTP: direct host_name.string instead of Cvar_VariableString hash lookup
	pszhost = host_name.string;
	if (pszhost && *pszhost == '\0')
	{
		if (gEntityInterface.pfnGetGameDescription != NULL)
			Cvar_Set("hostname", gEntityInterface.pfnGetGameDescription());
		else
			Cvar_Set("hostname", "Half-Life");
	}

	scr_centertime_off = 0.0f;
	if (startspot)
		Con_DPrintf("Spawn Server %s: [%s]\n", server, startspot);
	else
		Con_DPrintf("Spawn Server %s\n", server);

	g_LastScreenUpdateTime = 0.0f;
	g_psvs.spawncount = ++gHostSpawnCount;

	if (coop.value != 0.0f)
		Cvar_SetValue("deathmatch", 0.0f);

	current_skill = (int)(skill.value + 0.5f);
	if (current_skill < 0)
		current_skill = 0;
	else if (current_skill > 3)
		current_skill = 3;

	Cvar_SetValue("skill", current_skill);
	ContinueLoadingProgressBar("Server", 2, 0.0f);

	HPAK_CheckSize("custom");
	oldname[0] = 0;
	Q_strncpy(oldname, g_psv.name, sizeof(oldname) - 1);
	oldname[sizeof(oldname) - 1] = 0;
	Host_ClearMemory(FALSE);

	cl = g_psvs.clients;
	for (i = 0; i < g_psvs.maxclientslimit; i++, cl++)
		SV_ClearFrames(&cl->frames);

	SV_UPDATE_BACKUP = (g_psvs.maxclients == 1) ? SINGLEPLAYER_BACKUP : MULTIPLAYER_BACKUP;
	SV_UPDATE_MASK = (SV_UPDATE_BACKUP - 1);

	SV_AllocClientFrames();
	Q_memset(&g_psv, 0, sizeof(server_t));

#ifdef REHLDS_OPT_PEDANTIC
	g_rehlds_sv.modelsMap.clear();
#endif
#ifdef REHLDS_FIXES
	g_rehlds_sv.precachedGenericResourceCount = 0;
#endif // REHLDS_FIXES

	Q_strncpy(g_psv.oldname, oldname, sizeof(oldname) - 1);
	g_psv.oldname[sizeof(oldname) - 1] = 0;
	Q_strncpy(g_psv.name, server, sizeof(g_psv.name) - 1);
	g_psv.name[sizeof(g_psv.name) - 1] = 0;

	if (startspot)
	{
		Q_strncpy(g_psv.startspot, startspot, sizeof(g_psv.startspot) - 1);
		g_psv.startspot[sizeof(g_psv.startspot) - 1] = 0;
	}
	else
		g_psv.startspot[0] = 0;

	pr_strings = gNullString;
	gGlobalVariables.pStringBase = gNullString;

	if (g_psvs.maxclients == 1)
		Cvar_SetValue("sv_clienttrace", 1.0);

	g_psv.max_edicts = COM_EntsForPlayerSlots(g_psvs.maxclients);

	SV_DeallocateDynamicData();
	SV_ReallocateDynamicData();

	gGlobalVariables.maxEntities = g_psv.max_edicts;

	g_psv.edicts = (edict_t *)Hunk_AllocName(sizeof(edict_t) * g_psv.max_edicts, "edicts");
	g_psv.baselines = (entity_state_s *)Hunk_AllocName(sizeof(entity_state_t) * g_psv.max_edicts, "baselines");

	g_psv.datagram.buffername = "Server Datagram";
	g_psv.datagram.data = g_psv.datagram_buf;
	g_psv.datagram.maxsize = sizeof(g_psv.datagram_buf);
	g_psv.datagram.cursize = 0;
#ifdef REHLDS_FIXES
	g_psv.datagram.flags = SIZEBUF_ALLOW_OVERFLOW;
#endif

	g_psv.reliable_datagram.buffername = "Server Reliable Datagram";
#ifdef REHLDS_FIXES
	g_psv.reliable_datagram.data = g_rehlds_sv.reliableDatagramBuffer;
	g_psv.reliable_datagram.maxsize = sizeof(g_rehlds_sv.reliableDatagramBuffer);
#else
	g_psv.reliable_datagram.data = g_psv.reliable_datagram_buf;
	g_psv.reliable_datagram.maxsize = sizeof(g_psv.reliable_datagram_buf);
#endif
	g_psv.reliable_datagram.cursize = 0;

	g_psv.spectator.buffername = "Server Spectator Buffer";
#ifdef REHLDS_FIXES
	g_psv.spectator.data = g_rehlds_sv.spectatorBuffer;
	g_psv.spectator.maxsize = sizeof(g_rehlds_sv.spectatorBuffer);
	g_psv.spectator.flags = SIZEBUF_ALLOW_OVERFLOW;
#else
	g_psv.spectator.data = g_psv.spectator_buf;
	g_psv.spectator.maxsize = sizeof(g_psv.spectator_buf);
#endif

	g_psv.multicast.buffername = "Server Multicast Buffer";
	g_psv.multicast.data = g_psv.multicast_buf;
	g_psv.multicast.maxsize = sizeof(g_psv.multicast_buf);

	g_psv.signon.buffername = "Server Signon Buffer";
#ifdef REHLDS_FIXES
	g_psv.signon.data = g_rehlds_sv.signonData;
	g_psv.signon.maxsize = sizeof(g_rehlds_sv.signonData);
#else
	g_psv.signon.data = g_psv.signon_data;
	g_psv.signon.maxsize = sizeof(g_psv.signon_data);
#endif
	g_psv.signon.cursize = 0;

	g_psv.num_edicts = g_psvs.maxclients + 1;

	cl = g_psvs.clients;
	for (i = 1; i < g_psvs.maxclients; i++, cl++)
		cl->edict = &g_psv.edicts[i];

	gGlobalVariables.maxClients = g_psvs.maxclients;
	g_psv.time = 1.0f;
	g_psv.state = ss_loading;
	g_psv.paused = FALSE;
	SV_KtpPauseEpisodeReset();
	gGlobalVariables.time = 1.0f;

	R_ForceCVars((qboolean)(g_psvs.maxclients > 1));
	ContinueLoadingProgressBar("Server", 3, 0.0f);

	Q_snprintf(g_psv.modelname, sizeof(g_psv.modelname), "maps/%s.bsp", server);
	g_psv.worldmodel = Mod_ForName(g_psv.modelname, FALSE, FALSE);
	KTP_HeadnodeMaskReset();

	if (!g_psv.worldmodel)
	{
		Con_Printf("Couldn't spawn server %s\n", g_psv.modelname);
		g_psv.active = FALSE;
		return 0;
	}

#ifdef REHLDS_FIXES
	// Originally check was called only in singleplayer mode, that is why this "if" here (see Mod_LeafPVS, gPVS is not NULL for multiplayer)
	if (g_psvs.maxclients <= 1)
	{
		int row = (g_psv.worldmodel->numleafs + 7) / 8;
		if (row < 0 || row > (MAX_MAP_LEAFS / 8))
		{
			Sys_Error("%s: oversized g_psv.worldmodel->numleafs: %i", __func__, g_psv.worldmodel->numleafs);
		}
	}
#endif

	Sequence_OnLevelLoad(server);
	ContinueLoadingProgressBar("Server", 4, 0.0);
	if (gmodinfo.clientcrccheck)
	{
		char szDllName[64];
		Q_snprintf(szDllName, sizeof(szDllName), "cl_dlls//client.dll");
		COM_FixSlashes(szDllName);
		if (!MD5_Hash_File(g_psv.clientdllmd5, szDllName, FALSE, FALSE, NULL))
		{
			Con_Printf("Couldn't CRC client side dll:  %s\n", szDllName);
			g_psv.active = FALSE;
			return 0;
		}
	}
	ContinueLoadingProgressBar("Server", 6, 0.0);

	if (g_psvs.maxclients <= 1)
		g_psv.worldmapCRC = 0;
	else
	{
		CRC32_Init(&g_psv.worldmapCRC);
		if (!CRC_MapFile(&g_psv.worldmapCRC, g_psv.modelname))
		{
			Con_Printf("Couldn't CRC server map:  %s\n", g_psv.modelname);
			g_psv.active = FALSE;
			return 0;
		}
		CM_CalcPAS(g_psv.worldmodel);
	}

	g_psv.models[1] = g_psv.worldmodel;
	SV_ClearWorld();
	g_psv.model_precache_flags[1] |= RES_FATALIFMISSING;
	g_psv.model_precache[1] = g_psv.modelname;

#ifdef REHLDS_OPT_PEDANTIC
	{
		int __itmp = 1;
		g_rehlds_sv.modelsMap.put(ED_NewString(g_psv.modelname), __itmp);
	}
#endif

	g_psv.sound_precache[0] = pr_strings;
	g_psv.model_precache[0] = pr_strings;
#ifndef REHLDS_FIXES
	g_psv.generic_precache[0] = pr_strings;

	for (i = 1; i < g_psv.worldmodel->numsubmodels; i++)
	{
		g_psv.model_precache[i + 1] = localmodels[i];
		g_psv.models[i + 1] = Mod_ForName(localmodels[i], FALSE, FALSE);
		g_psv.model_precache_flags[i + 1] |= RES_FATALIFMISSING;

#ifdef REHLDS_OPT_PEDANTIC
		{
			int __itmp = i + 1;
			g_rehlds_sv.modelsMap.put(g_psv.model_precache[i + 1], __itmp);
		}
#endif
	}
#endif // REHLDS_FIXES

	Q_memset(&g_psv.edicts->v, 0, sizeof(entvars_t));

	g_psv.edicts->free = FALSE;
	g_psv.edicts->v.modelindex = 1;
	g_psv.edicts->v.model = (size_t)g_psv.worldmodel - (size_t)pr_strings;
	g_psv.edicts->v.solid = SOLID_BSP;
	g_psv.edicts->v.movetype = MOVETYPE_PUSH;

	if (coop.value == 0.0f)
		gGlobalVariables.deathmatch_ = deathmatch.value;
	else
		gGlobalVariables.coop_ = coop.value;

	gGlobalVariables.serverflags = g_psvs.serverflags;
	gGlobalVariables.mapname = (size_t)g_psv.name - (size_t)pr_strings;
	gGlobalVariables.startspot = (size_t)g_psv.startspot - (size_t)pr_strings;
	SV_SetMoveVars(&sv_movevars);

	return 1;
}

void SV_LoadEntities(void)
{
#ifdef REHLDS_FIXES
	if (sv_use_entity_file.value > 0.0f)
	{
		char name[MAX_PATH];
		Q_snprintf(name, sizeof(name), "maps/%s.ent", g_psv.name);

		if (!FS_FileExists(name))
		{
			if (sv_use_entity_file.value > 1.0f)
			{
				FILE *f = FS_Open(name, "wb");
				if (f)
				{
					FS_Write(g_psv.worldmodel->entities, Q_strlen(g_psv.worldmodel->entities), 1, f);
					FS_Close(f);
				}
			}
		}
		else
		{
			FILE *f = FS_Open(name, "rb");
			if (f)
			{
				Con_Printf("Using custom entity file: %s\n", name);

				unsigned int nFileSize = FS_Size(f);
				char *pszInputStream = (char *)Mem_Malloc(nFileSize + 1);
				if (!pszInputStream)
				{
					Sys_Error("%s: Could not allocate space for entity file of %i bytes", __func__, nFileSize + 1);
				}

				FS_Read(pszInputStream, nFileSize, 1, f);
				pszInputStream[nFileSize] = '\0';

				ED_LoadFromFile(pszInputStream);
				Mem_Free(pszInputStream);
				FS_Close(f);
				return;
			}
		}

		Con_Printf("Using default entities...\n");
	}

#endif  // REHLDS_FIXES
	ED_LoadFromFile(g_psv.worldmodel->entities);
}

void SV_ClearEntities(void)
{
	int i;
	edict_t *pEdict;

	for (i = 0; i < g_psv.num_edicts; i++)
	{
		pEdict = &g_psv.edicts[i];

		if (!pEdict->free)
			ReleaseEntityDLLFields(pEdict);
	}
}
int RegUserMsg_internal(const char *pszName, int iSize)
{
	if (giNextUserMsg >= MAX_USERMESSAGES)
		return 0;

	if (iSize > MAX_USER_MSG_DATA)
		return 0;

	if (!pszName || Q_strlen(pszName) >= MAX_USERMESSAGES_LENGTH - 1)
		return 0;

	// KTP: Search sv_gpUserMsgs (messages already sent to clients)
	UserMsg *pUserMsgs = sv_gpUserMsgs;
	while (pUserMsgs)
	{
		if (!Q_strcmp(pszName, pUserMsgs->szName))
			return pUserMsgs->iMsg;

		pUserMsgs = pUserMsgs->next;
	}

	// KTP: Also search sv_gpNewUserMsgs (newly registered messages not yet sent to clients)
	pUserMsgs = sv_gpNewUserMsgs;
	while (pUserMsgs)
	{
		if (!Q_strcmp(pszName, pUserMsgs->szName))
			return pUserMsgs->iMsg;

		pUserMsgs = pUserMsgs->next;
	}

	UserMsg *pNewMsg = (UserMsg *)Mem_ZeroMalloc(sizeof(UserMsg));
	pNewMsg->iMsg = giNextUserMsg++;
	pNewMsg->iSize = iSize;
	Q_strcpy(pNewMsg->szName, pszName);
	pNewMsg->next = sv_gpNewUserMsgs;
	sv_gpNewUserMsgs = pNewMsg;

	return pNewMsg->iMsg;
}

int EXT_FUNC RegUserMsg(const char *pszName, int iSize)
{
	return g_RehldsHookchains.m_PF_RegUserMsg_I.callChain(RegUserMsg_internal, pszName, iSize);
}

uint32_t CIDRToMask(int cidr)
{
	return htonl(0xFFFFFFFFull << (32 - cidr));
}

uint32_t IPToMask(uint32_t ipaddress)
{
	union
	{
		uint32_t u32;
		uint8_t octets[4];
	} compare;
	compare.u32 = ipaddress;

	uint32_t mask = 0xFFFFFFFF;

	for (int i = 3; i != -1; i--)
	{
		if (compare.octets[i])
			break;

		mask >>= 8;
	}

	return mask;
}

bool CanBeWrittenWithoutCIDR(const ipfilter_t &f)
{
	return f.cidr == -1;
}

void FilterToString(const ipfilter_t &f, char *s)
{
	const uint8* b = f.compare.octets;

	if (CanBeWrittenWithoutCIDR(f))
		Q_sprintf(s, "%i.%i.%i.%i", b[0], b[1], b[2], b[3]);
	else
		Q_sprintf(s, "%i.%i.%i.%i/%i", b[0], b[1], b[2], b[3], f.cidr);
}

bool IsFilterIncludesAnotherFilter(const ipfilter_t &f, const ipfilter_t &f2)
{
	return f2.mask >= f.mask
		&& (f2.compare.u32 & f.mask) == f.compare.u32;
}

qboolean StringToFilter(const char *s, ipfilter_t *f)
{
	if (s[0] == '\0')
	{
		Con_Printf("Bad filter address: empty string\n");
		return false;
	}

	bool expectOnlyDigit = true;
	bool hasCIDR = false;
	size_t numberCount = 1;
	int num = 0;
	f->compare.u32 = 0;

	for (size_t i = 0; s[i] != '\0'; i++)
	{
		if (s[i] >= '0' && s[i] <= '9')
		{
			num *= 10;
			num += s[i] - '0';

			if (hasCIDR)
			{
				if (num < 0 || num > 32)
				{
					Con_Printf("Bad filter address: invalid CIDR, got %d\n", num);
					return false;
				}

				f->cidr = num;
			}
			else
			{
				if (num < 0 || num > 255)
				{
					Con_Printf("Bad filter address: invalid octet, got %d\n", num);
					return false;
				}

				f->compare.octets[numberCount - 1] = (uint8_t)num;
			}

			expectOnlyDigit = false;

			continue;
		}

		// We expect only digit
		if (expectOnlyDigit)
		{
			Con_Printf("Bad filter address: expected digit, but got '%c'\n", s[i]);
			return false;
		}
		// Last number
		if (hasCIDR)
		{
			Con_Printf("Bad filter address: expected end of string or digit, but got '%c'\n", s[i]);
			return false;
		}
		if (numberCount == 4 && s[i] != '/')
		{
			Con_Printf("Bad filter address: expected slash delimiter, but got '%c'\n", s[i]);
			return false;
		}
		if (numberCount != 4 && s[i] != '.' && s[i] != '/')
		{
			Con_Printf("Bad filter address: expected dot or slash delimiter, but got '%c'\n", s[i]);
			return false;
		}

		numberCount++;

		num = 0;

		if (s[i] == '/')
			hasCIDR = true;

		expectOnlyDigit = true;
	}
	if (expectOnlyDigit)
	{
		Con_Printf("Bad filter address: expected digit, but got end of string\n");
		return false;
	}

	if (hasCIDR)
	{
		f->mask = CIDRToMask(f->cidr);
		f->compare.u32 &= f->mask;
		if (f->cidr % 8 == 0
		 && f->mask == IPToMask(f->compare.u32))
			f->cidr = -1;
	}
	else
	{
		f->mask = IPToMask(f->compare.u32);
		f->cidr = -1;
	}

	return true;
}

USERID_t *SV_StringToUserID(const char *str)
{
	static USERID_t id;
	Q_memset(&id, 0, sizeof(id));

#ifdef REHLDS_FIXES
	if (!str || Q_strlen(str) < 7) //also check the length of identifier
		return &id;
#else
	if (!str || !*str)
		return &id;
#endif

	char szTemp[128];
	const char *pszUserID = str + 6;
	if (Q_strnicmp(str, "STEAM_", 6))
	{
		Q_strncpy(szTemp, pszUserID, sizeof(szTemp) - 1);
		id.idtype = AUTH_IDTYPE_VALVE;
	}
	else
	{
		Q_strncpy(szTemp, pszUserID, sizeof(szTemp) - 1);
		id.idtype = AUTH_IDTYPE_STEAM;
	}
	szTemp[127] = 0;
	id.m_SteamID = Steam_StringToSteamID(szTemp);

	return &id;
}

void EXT_FUNC SV_SerializeSteamid(USERID_t* id, USERID_t* serialized)
{
	*serialized = *id;
}

void sv_cheats_hook_callback(cvar_t *cvar)
{
	int i;
	client_t *client = NULL;

	if (!Host_IsServerActive())
		return;

	for (i = 0; i < g_psvs.maxclients; i++)
	{
		client = &g_psvs.clients[i];

		if (!client->fakeclient && (client->active || client->spawned || client->connected))
		{
			MSG_WriteByte(&client->netchan.message, svc_sendextrainfo);
			MSG_WriteString(&client->netchan.message, "");
			MSG_WriteByte(&client->netchan.message, sv_cheats.value != 0);
		}
	}
}

void mapcyclefile_hook_callback(cvar_t *cvar)
{
	char buf[MAX_PATH + 4];

	if (!Q_strcmp(COM_FileExtension(cvar->string), "txt"))
		return;

	Q_snprintf(buf, sizeof(buf) - 3, "%s.txt", cvar->string);

	if (!Q_strcmp(COM_FileExtension(buf), "txt"))
		Cvar_DirectSet(cvar, buf);
	else
		Cvar_DirectSet(cvar, "mapcycle.txt");
}

// KTP: Hostname broadcast control
// ktp_hostname_broadcast cvar controls whether hostname changes trigger client updates
// 0 = just update serverinfo (safe, no disruption)
// 1 = broadcast svc_serverinfo to all clients (updates scoreboard but respawns players)
// AMXX plugins should only set this to 1 when safe (e.g., practice mode, not during match)
cvar_t ktp_hostname_broadcast = { "ktp_hostname_broadcast", "0", 0, 0.0f, NULL };

// KTP: Silent pause control
// ktp_silent_pause cvar controls whether pause notification is sent to clients
// 0 = normal pause behavior (clients see "PAUSED" overlay)
// 1 = silent pause (physics frozen server-side, clients don't see overlay)
// WARNING: Silent pause may cause client prediction desync - test carefully
cvar_t ktp_silent_pause = { "ktp_silent_pause", "0", 0, 0.0f, NULL };

// KTP: Deploy sentinel — count of extension DLLs successfully loaded from
// extensions.ini. An extension-load failure otherwise degrades to vanilla
// HLDS with a single console line; restart/deploy scripts assert this via
// rcon ("ktp_extension_loaded" must be >= 1) instead of trusting silence.
// Extension load is once per process (latched by dll_initialized), so the
// count never needs a runtime reset.
cvar_t ktp_extension_loaded = { "ktp_extension_loaded", "0", 0, 0.0f, NULL };

// KTP: Frame profiling system
// ktp_profile_frame: 0 = disabled, 1 = enabled
// ktp_profile_interval: seconds between summary logs (default 10)
cvar_t ktp_profile_frame = { "ktp_profile_frame", "0", 0, 0.0f, NULL };
cvar_t ktp_profile_interval = { "ktp_profile_interval", "10", 0, 0.0f, NULL };
cvar_t ktp_profile_spike_threshold = { "ktp_profile_spike_threshold", "5.0", 0, 0.0f, NULL };
cvar_t ktp_profile_steam_detail = { "ktp_profile_steam_detail", "0", 0, 0.0f, NULL };
// Minimum share of the spike frame a phase must own before its detail line is
// emitted. 0 restores the pre-.931 always-emit behaviour. Not archived and set in
// no shipped cfg, so an rcon override reverts at the next restart.
// Unclamped on purpose, and a [0,1] clamp would change no output: the phases
// partition the frame, so a share above 1 leaves [KTP_SPIKE_IO] as the only detail
// line via its no-other-detail backstop, while a negative share behaves exactly as
// 0. The gates are >=, so clamping to 1.0 would CREATE the one case where a phase
// owning the whole frame still emits, rather than remove it.
cvar_t ktp_profile_spike_phase_share = { "ktp_profile_spike_phase_share", "0.25", 0, 0.0f, NULL };
// Sub-toggle for the [KTP_PROFILE] net: record, under the ktp_profile_frame
// master. Default 1 so the record appears wherever profiling is already on —
// it exists to explain hitreg reports the CPU records cannot see, and a
// default-0 field nobody enables measures nothing. 0 = suppress the line only;
// the counters still accumulate (cost is a few compares per client packet).
cvar_t ktp_profile_net = { "ktp_profile_net", "1", 0, 0.0f, NULL };

// KTP: Profiling accumulators (static to preserve across frames)
static double g_ktp_profile_acc_readpackets = 0.0;
static double g_ktp_profile_acc_physics = 0.0;
static double g_ktp_profile_acc_misc1 = 0.0;
static double g_ktp_profile_acc_sendmessages = 0.0;
static double g_ktp_profile_acc_post = 0.0;
static double g_ktp_profile_acc_steam = 0.0;
static double g_ktp_profile_acc_full = 0.0;
static int g_ktp_profile_acc_frames = 0;
static int g_ktp_profile_acc_edicts_max = 0;
static double g_ktp_profile_last_log_time = 0.0;

// KTP: Peak tracking for worst-case analysis
static double g_ktp_profile_peak_readpackets = 0.0;
static double g_ktp_profile_peak_physics = 0.0;
static double g_ktp_profile_peak_misc1 = 0.0;
static double g_ktp_profile_peak_sendmessages = 0.0;
static double g_ktp_profile_peak_post = 0.0;
static double g_ktp_profile_peak_steam = 0.0;
static double g_ktp_profile_peak_full = 0.0;

// KTP: Global profiling enable flag (set once per frame, read by all sub-functions)
bool g_ktp_profiling_enabled = false;

// KTP: Spike alert rate limiter
static double g_ktp_profile_last_spike_time = 0.0;

// KTP: Inter-frame gap tracking (time between end of one SV_Frame_Internal and start of next)
static double g_ktp_profile_prev_frame_end = 0.0;   // timestamp of previous frame's end
static double g_ktp_profile_acc_interframe = 0.0;    // accumulated inter-frame gap time
static double g_ktp_profile_peak_interframe = 0.0;   // worst inter-frame gap
static int g_ktp_profile_acc_interframe_count = 0;    // frames contributing to interframe avg
static double g_ktp_profile_last_gap_spike_time = 0.0; // rate limiter for gap spike alerts

// KTP: SV_ReadPackets detail (populated per frame, read by spike logger)
// Not static — forward-declared before SV_ReadPackets() for visibility
int g_ktp_read_pkt_count = 0;           // total packets processed
int g_ktp_read_pkt_connectionless = 0;   // connectionless packets
int g_ktp_read_pkt_client = 0;           // client packets
int g_ktp_read_pkt_fragment = 0;          // fragment reassemblies
double g_ktp_read_time_recv = 0.0;        // time in NET_GetPacket calls
double g_ktp_read_time_process = 0.0;     // time processing packets
double g_ktp_read_worst_pkt = 0.0;        // worst single packet processing time

// KTP: Physics sub-phase timing (populated by SV_Physics in sv_phys.cpp)
extern double g_ktp_phys_startframe;
extern double g_ktp_phys_entloop;
extern double g_ktp_phys_startframe_peak;  // interval peaks, reset below
extern double g_ktp_phys_entloop_peak;

// KTP: Log/console I/O timing. Frame accumulators are written by Log_Printf
// (sv_log.cpp) and Con_Printf (sys_dll.cpp), reset each frame below. Note
// conio is a subset of logio whenever mp_logecho is on, and Log_Printf calls
// made between frames (Cbuf_Execute) land in the next frame's bucket.
double g_ktp_logio_frame = 0.0;
// Atomic microseconds, not a double: Con_Printf is reachable from the Steam and
// -netthread background threads on sendto error paths, so a plain double is a torn
// read away from printing garbage on the conprintf_worst tripwire.
std::atomic<uint32> g_ktp_conio_frame_us(0);
double g_ktp_logio_worst = 0.0;
std::atomic<uint32> g_ktp_conio_worst_us(0);

// KTP: Net-health accumulators for the [KTP_PROFILE] net: record. Running
// peaks/counters updated at the packet sites, never boundary-frame samples;
// all reset in KTP_ProfileResetInterval. Game thread only. The per-client
// ping window is a parallel array — client_t is ABI-exposed to the game DLL
// and ReAPI, so it never grows a field.
uint32 g_ktp_net_ignorecmd_hits = 0;    // clockwindow penalties imposed (SV_CheckCmdTimes)
uint32 g_ktp_net_drops = 0;             // move-packet sequence gaps, including the ones backups recover
uint32 g_ktp_net_latzero = 0;           // packets from active clients with latency 0 = no lagcomp rewind
int g_ktp_net_choke_peak = 0;           // worst consecutive choke run on any client
float g_ktp_net_loss_peak = 0.0f;       // worst client-reported packet loss %
int g_ktp_net_loss_peak_slot = -1;
float g_ktp_net_latency_peak = 0.0f;    // worst single-packet latency
int g_ktp_net_latency_peak_slot = -1;
float g_ktp_net_ping_min[MAX_CLIENTS];
float g_ktp_net_ping_max[MAX_CLIENTS];
// sv_maxunlag clamp (SV_SetupMove). A bare hit count cannot separate a client
// 5ms over the ceiling from one 700ms over, and those are different problems —
// so the excess actually clamped off is recorded alongside the count.
uint32 g_ktp_net_maxunlag_hits = 0;
float g_ktp_net_maxunlag_excess_peak = 0.0f;
int g_ktp_net_maxunlag_excess_slot = -1;
// sv_maxunlag_shadow: what a candidate ceiling WOULD have rewound to, from the
// same inputs. Arithmetic on the live pass — no second rewind.
uint32 g_ktp_net_shadow_hits = 0;
float g_ktp_net_shadow_peak = 0.0f;
int g_ktp_net_shadow_peak_slot = -1;
// Interval slot masks, set at the packet site — a boundary-frame scan misses a
// client who toggled cl_lc off mid-interval or left before the boundary, which
// is exactly the population this record exists to catch. MAX_CLIENTS is 32, so
// one uint32 covers the fleet's slot space.
uint32 g_ktp_net_seen_mask = 0;         // slots that carried human traffic this interval
uint32 g_ktp_net_lagcomp_mask = 0;      // seen slots that ever had !lw || !lc this interval
// Connection generation per slot: a new occupant must not inherit the previous
// player's ping window or lagcomp flag mid-interval. Deliberately NOT reset per
// interval. SV_New_f re-stamps connection_started on every map, so the window
// restarts at each changelevel; the net_session: rollup does not use it for that.
double g_ktp_net_ping_stamp[MAX_CLIENTS];
// Per-slot drops/latzero. The server-wide totals above answer "how much" and
// never "who", which is the question every drop burst has raised so far.
uint32 g_ktp_net_drops_slot[MAX_CLIENTS];
uint32 g_ktp_net_latzero_slot[MAX_CLIENTS];
// Datagrams handed to a client's netchan. Every other field here measures what
// arrived; this is the only one that measures what left, and the update rate it
// answers has been arithmetic off the frame grid rather than a count.
uint32 g_ktp_net_updates = 0;
uint32 g_ktp_net_updates_slot[MAX_CLIENTS];
uint32 g_ktp_net_send_gap_hist[KTP_NET_SEND_GAP_HIST_N];
uint32 g_ktp_net_send_gaps = 0;
double g_ktp_net_send_last[MAX_CLIENTS];
// Rewind outcome (SV_SetupMove). Attempts partition into miss and success, so
// the success count is derived at the emit site rather than counted twice.
uint32 g_ktp_rewind_attempts = 0;
uint32 g_ktp_rewind_miss = 0;
uint32 g_ktp_rewind_skip = 0;
uint32 g_ktp_rewind_miss_slot[MAX_CLIENTS];
float g_ktp_rewind_depth_peak = 0.0f;
int g_ktp_rewind_depth_slot = -1;
float g_ktp_rewind_dist_peak_sq = 0.0f;
int g_ktp_rewind_dist_slot = -1;
uint32 g_ktp_net_subinterval = 0;
uint32 g_ktp_net_subinterval_slot[MAX_CLIENTS];
uint32 g_ktp_net_connecting_mask = 0;
uint32 g_ktp_net_established_mask = 0;
uint32 g_ktp_net_synth_ms = 0;
uint32 g_ktp_net_synth_ms_slot[MAX_CLIENTS];
uint32 g_ktp_net_interp_cap_hits = 0;
uint32 g_ktp_net_interp_floor_hits = 0;
float g_ktp_net_interp_diff_peak = 0.0f;
int g_ktp_net_interp_diff_slot = -1;
ktp_net_session_t g_ktp_net_session[MAX_CLIENTS];
ktp_net_client_t g_ktp_net_client[MAX_CLIENTS];
// logio split: which sink blocks — logaddr = Netchan_OutOfBandPrint UDP sendto
// per logaddress (HLStatsX), file = FS_FPrintf to qconsole.log on disk.
double g_ktp_logaddr_io_frame = 0.0;
double g_ktp_file_io_frame = 0.0;
double g_ktp_logaddr_io_worst = 0.0;
double g_ktp_file_io_worst = 0.0;

// KTP: Async log writer (sv_log.cpp). With ktp_log_async on, file_worst above
// measures only the enqueue; these expose the writer thread's side of it.
extern cvar_t ktp_log_async;
extern std::atomic<uint32> g_ktp_logq_drops;
extern std::atomic<uint32> g_ktp_fileq_worst_us;
uint32 KTP_Steam_CallbackDrops(void);
extern std::atomic<uint32> g_ktp_logq_ctl_drops;
qboolean KTP_Log_WriterAlive(void);
// KTP: qconsole.log lines lost (sys_dll.cpp) — a background thread printed before
// the handle existed, or the open or the write failed. Lifetime. Nonzero is NOT
// only an early-boot artifact: it also covers a runtime `condebug` enable, and it
// keeps climbing for the whole session if the open never succeeds.
extern std::atomic<uint32> g_ktp_condbg_drops;

// KTP: Page-fault counters at frame start, for spike-frame deltas. Only
// consumed by spike alerts, so the snapshot is skipped when those are off
// (getrusage is the one real syscall in the profiling hot path). The valid
// flag keeps a mid-frame threshold flip from producing a delta against a
// stale snapshot.
#ifndef _WIN32
static long g_ktp_ru_minflt_frame_start = 0;
static long g_ktp_ru_majflt_frame_start = 0;
static bool g_ktp_ru_frame_start_valid = false;
#endif

// KTP: Physics sub-phase timing for the paused else-branch in SV_Frame_Internal.
// SV_Physics() is skipped when g_psv.paused is set, so startframe/entloop globals
// above retain stale values from whichever frame last ran SV_Physics. These two
// capture the paused path's own work (pfnStartFrame + SV_UpdatePausedHUD) so
// [KTP_SPIKE_PHYS] on a paused-frame spike isn't misleading.
double g_ktp_phys_paused_startframe = 0.0;
double g_ktp_phys_paused_hud = 0.0;

// KTP: Per-client send timing (non-static — forward-declared before SV_SendClientMessages)
double g_ktp_send_worst_client_time = 0.0;
int g_ktp_send_worst_client_slot = -1;
int g_ktp_send_client_count = 0;
// Interval peaks. The three above reset every frame, so the interval summary was
// printing whichever frame happened to cross the boundary and never the spike.
double g_ktp_send_worst_time_peak = 0.0;
int g_ktp_send_worst_slot_peak = -1;
int g_ktp_send_count_peak = 0;

// KTP: Telemetry samplers. Callers gate on g_ktp_profiling_enabled so the hot
// path pays nothing when off; what fails silently — the proxy exclusion, the
// slot bound, the drop clamp — lives in here where a test can hold it.
static bool KTP_NetSlotUsable(int slot, qboolean proxy)
{
	return !proxy && slot >= 0 && slot < MAX_CLIENTS;
}

void KTP_NetSamplePacket(int slot, qboolean proxy, int lw, int lc, float latency,
	double connection_started, qboolean latzero_eligible, qboolean subinterval, qboolean connecting)
{
	if (!KTP_NetSlotUsable(slot, proxy))
		return;

	uint32 bit = 1u << slot;

	// A new occupant in a reused slot must not inherit the previous player's
	// ping window or lagcomp flag mid-interval.
	if (g_ktp_net_ping_stamp[slot] != connection_started)
	{
		g_ktp_net_ping_stamp[slot] = connection_started;
		g_ktp_net_ping_min[slot] = 9999.0f;
		g_ktp_net_ping_max[slot] = -9999.0f;
		g_ktp_net_lagcomp_mask &= ~bit;
	}

	g_ktp_net_seen_mask |= bit;
	ktp_net_session_t *session = &g_ktp_net_session[slot];
	++session->packets;

	// Sticky for the interval: lw/lc are re-derived on every userinfo update, so
	// a mid-interval cl_lc 0 stretch must not vanish before the boundary scan.
	if (!lw || !lc)
		g_ktp_net_lagcomp_mask |= bit;

	// Only entity updates stamp a frame's senttime, and they start at
	// fully_connected; an ack before that pairs with a stale stamp.
	if (connecting)
	{
		g_ktp_net_connecting_mask |= bit;
		return;
	}
	g_ktp_net_established_mask |= bit;

	if (latency > 0.0f)
	{
		if (latency > g_ktp_net_latency_peak)
		{
			g_ktp_net_latency_peak = latency;
			g_ktp_net_latency_peak_slot = slot;
		}
		if (latency < g_ktp_net_ping_min[slot])
			g_ktp_net_ping_min[slot] = latency;
		if (latency > g_ktp_net_ping_max[slot])
			g_ktp_net_ping_max[slot] = latency;

		session->latency_sum += latency;
		++session->latency_n;
		if (latency > session->latency_max)
			session->latency_max = latency;
		if (session->latency_prev > 0.0f)
		{
			session->jitter_sum += fabs(latency - session->latency_prev);
			++session->jitter_n;
		}
		session->latency_prev = latency;
	}
	else if (latzero_eligible)
	{
		// Either way SV_SetupMove rewinds to now for every shot in this packet;
		// the split is about why, and a sub-interval client is not degraded.
		if (subinterval)
		{
			++g_ktp_net_subinterval;
			++g_ktp_net_subinterval_slot[slot];
			++session->subinterval;
		}
		else
		{
			++g_ktp_net_latzero;
			++g_ktp_net_latzero_slot[slot];
			++session->latzero;
		}
	}
}

uint32 KTP_NetSampleDrops(int slot, qboolean proxy, int net_drop)
{
	// The < 24 clamp mirrors the replay gate in SV_ParseMove and caps what a
	// crafted sequence number can add — net_drop is client-influenced, 30-bit.
	if (net_drop <= 0 || net_drop >= 24 || !KTP_NetSlotUsable(slot, proxy))
		return 0;

	g_ktp_net_drops += net_drop;
	g_ktp_net_drops_slot[slot] += net_drop;
	return (uint32)net_drop;
}

void KTP_NetSampleUpdate(int slot, qboolean proxy)
{
	if (!KTP_NetSlotUsable(slot, proxy))
		return;

	++g_ktp_net_updates;
	++g_ktp_net_updates_slot[slot];
}

void KTP_NetSampleSend(int slot, qboolean proxy, double now)
{
	if (!KTP_NetSlotUsable(slot, proxy))
		return;

	double last = g_ktp_net_send_last[slot];
	g_ktp_net_send_last[slot] = now;
	if (last <= 0.0 || now < last)
		return;

	// Nearest bin, so a 10 ms gap that float subtraction leaves at 9999.9999 us is 10000.
	double bin = (now - last) * 1.0e6 / KTP_NET_SEND_GAP_BIN_US + 0.5;
	int b = (bin >= (double)(KTP_NET_SEND_GAP_HIST_N - 1)) ? KTP_NET_SEND_GAP_HIST_N - 1 : (int)bin;
	++g_ktp_net_send_gap_hist[b];
	++g_ktp_net_send_gaps;
}

void KTP_NetSendForget(int slot)
{
	if (slot >= 0 && slot < MAX_CLIENTS)
		g_ktp_net_send_last[slot] = 0.0;
}

uint32 KTP_NetSendGapPercentileUs(int pct)
{
	return KTP_HistPercentile(g_ktp_net_send_gap_hist, KTP_NET_SEND_GAP_HIST_N, g_ktp_net_send_gaps, pct)
		* KTP_NET_SEND_GAP_BIN_US;
}

void KTP_RewindAttempt(int slot, qboolean proxy)
{
	if (!KTP_NetSlotUsable(slot, proxy))
		return;

	++g_ktp_rewind_attempts;
}

void KTP_RewindMiss(int slot, qboolean proxy)
{
	if (!KTP_NetSlotUsable(slot, proxy))
		return;

	++g_ktp_rewind_miss;
	++g_ktp_rewind_miss_slot[slot];
}

void KTP_RewindDepth(int slot, qboolean proxy, float depth)
{
	if (!KTP_NetSlotUsable(slot, proxy) || depth <= g_ktp_rewind_depth_peak)
		return;

	g_ktp_rewind_depth_peak = depth;
	g_ktp_rewind_depth_slot = slot;
}

void KTP_RewindSkip(qboolean proxy)
{
	if (proxy)
		return;

	++g_ktp_rewind_skip;
}

void KTP_RewindDist(int slot, qboolean proxy, float dist_sq)
{
	if (!KTP_NetSlotUsable(slot, proxy) || dist_sq <= g_ktp_rewind_dist_peak_sq)
		return;

	g_ktp_rewind_dist_peak_sq = dist_sq;
	g_ktp_rewind_dist_slot = slot;
}

int KTP_NetWorstSlot(const uint32 *counts, uint32 *out_count)
{
	int worst = -1;
	uint32 best = 0;

	for (int i = 0; i < MAX_CLIENTS; i++)
	{
		if (counts[i] > best)
		{
			best = counts[i];
			worst = i;
		}
	}

	if (out_count)
		*out_count = best;

	return worst;
}

void KTP_NetSampleMove(int slot, qboolean proxy, int numcmds, int net_drop, int numbackup, int lastcmd_msec)
{
	uint32 dropped = KTP_NetSampleDrops(slot, proxy, net_drop);
	if (!KTP_NetSlotUsable(slot, proxy))
		return;

	ktp_net_session_t *session = &g_ktp_net_session[slot];
	if (numcmds > 0)
		session->cmds += numcmds;
	session->drops += dropped;

	uint32 synth = KTP_NetSynthMs(net_drop, numbackup, lastcmd_msec);
	if (!synth)
		return;

	g_ktp_net_synth_ms += synth;
	g_ktp_net_synth_ms_slot[slot] += synth;
	session->synth_ms += synth;
}

void KTP_NetSampleLoss(int slot, qboolean proxy, float loss)
{
	// Proxies excluded — the HLTV proxy's WAN loss is not a player problem.
	if (!KTP_NetSlotUsable(slot, proxy))
		return;

	ktp_net_session_t *session = &g_ktp_net_session[slot];
	session->loss_sum += loss;
	++session->loss_n;
	if (loss > session->loss_max)
		session->loss_max = loss;

	if (loss > g_ktp_net_loss_peak)
	{
		g_ktp_net_loss_peak = loss;
		g_ktp_net_loss_peak_slot = slot;
	}
}

void KTP_NetSampleInterp(int slot, qboolean proxy, float declared, float used, qboolean capped, qboolean floored)
{
	if (!KTP_NetSlotUsable(slot, proxy))
		return;

	if (capped)
	{
		++g_ktp_net_interp_cap_hits;
		++g_ktp_net_client[slot].interp_cap;
	}
	if (floored)
	{
		++g_ktp_net_interp_floor_hits;
		++g_ktp_net_client[slot].interp_floor;
	}

	float diff = used - declared;
	if (diff < 0.0f)
		diff = -diff;
	if (diff > g_ktp_net_interp_diff_peak)
	{
		g_ktp_net_interp_diff_peak = diff;
		g_ktp_net_interp_diff_slot = slot;
	}
}

void KTP_NetSampleIgnoreCmd(int slot, qboolean proxy)
{
	if (!KTP_NetSlotUsable(slot, proxy))
		return;

	++g_ktp_net_ignorecmd_hits;
	++g_ktp_net_session[slot].ignorecmd_hits;
}

uint32 KTP_NetSynthMs(int net_drop, int numbackup, int lastcmd_msec)
{
	// net_drop is client-influenced; past sv_timeout's default the client would have been dropped.
	const int freeze_ms_max = 60000;

	if (net_drop <= 0 || lastcmd_msec <= 0)
		return 0;

	// SV_ParseMove replays nothing at >= 24: the player stands still for the whole gap.
	if (net_drop >= 24)
	{
		if (net_drop > freeze_ms_max)
			net_drop = freeze_ms_max;
		uint32 frozen = (uint32)net_drop * (uint32)lastcmd_msec;
		return frozen > (uint32)freeze_ms_max ? (uint32)freeze_ms_max : frozen;
	}

	// Gaps up to numbackup come back exactly from the backup copies; only the rest replays lastcmd.
	if (numbackup < 0)
		numbackup = 0;
	if (net_drop <= numbackup)
		return 0;

	return (uint32)(net_drop - numbackup) * (uint32)lastcmd_msec;
}

int KTP_NetPopulation(int *lat_pop, int *jit_pop)
{
	static const float lat_edges[KTP_NET_LAT_POP_N - 2] = { 0.025f, 0.050f, 0.100f, 0.150f, 0.300f };
	static const float jit_edges[KTP_NET_JIT_POP_N - 1] = { 0.010f, 0.025f, 0.050f, 0.100f };
	int connecting = 0;

	for (int b = 0; b < KTP_NET_LAT_POP_N; b++)
		lat_pop[b] = 0;
	for (int b = 0; b < KTP_NET_JIT_POP_N; b++)
		jit_pop[b] = 0;

	for (int i = 0; i < MAX_CLIENTS; i++)
	{
		uint32 bit = 1u << i;
		if (!(g_ktp_net_seen_mask & bit))
			continue;
		if (g_ktp_net_connecting_mask & bit)
			connecting++;
		if (!(g_ktp_net_established_mask & bit))
			continue;

		if (g_ktp_net_ping_max[i] < g_ktp_net_ping_min[i])
		{
			lat_pop[0]++;
			continue;
		}

		int b = 0;
		while (b < KTP_NET_LAT_POP_N - 2 && g_ktp_net_ping_max[i] >= lat_edges[b])
			b++;
		lat_pop[1 + b]++;

		float spread = g_ktp_net_ping_max[i] - g_ktp_net_ping_min[i];
		int j = 0;
		while (j < KTP_NET_JIT_POP_N - 1 && spread >= jit_edges[j])
			j++;
		jit_pop[j]++;
	}

	return connecting;
}

void KTP_NetSessionBegin(int slot, double now)
{
	if (slot < 0 || slot >= MAX_CLIENTS)
		return;

	Q_memset(&g_ktp_net_session[slot], 0, sizeof(g_ktp_net_session[slot]));
	g_ktp_net_session[slot].started = now;
}

qboolean KTP_NetSessionTake(int slot, qboolean proxy, qboolean fakeclient, ktp_net_session_t *out)
{
	if (slot < 0 || slot >= MAX_CLIENTS)
		return FALSE;

	*out = g_ktp_net_session[slot];
	// Cleared before the checks, so a refused take leaves nothing for the next occupant.
	Q_memset(&g_ktp_net_session[slot], 0, sizeof(g_ktp_net_session[slot]));

	if (proxy || fakeclient)
		return FALSE;

	return (out->packets || out->cmds) ? TRUE : FALSE;
}

void KTP_NetSessionEmit(client_t *cl)
{
	int slot = cl - g_psvs.clients;
	ktp_net_session_t s;

	if (!KTP_NetSessionTake(slot, cl->proxy, cl->fakeclient, &s))
		return;

	if (!g_ktp_profiling_enabled || ktp_profile_net.value == 0.0f)
		return;

	// steamid is the join key to HLStatsX; the whole connection, across every map it spanned.
	Log_Printf("[KTP_PROFILE] net_session: client=%d(%s) steamid=%s dur=%.0fs pkts=%u cmds=%u drops=%u latzero=%u subinterval=%u synth_ms=%u ignorecmd_hits=%u latency_avg=%.1fms latency_max=%.1fms jitter_avg=%.1fms loss_avg=%.1f loss_max=%.0f\n",
		slot, cl->name, SV_GetClientIDString(cl),
		s.started > 0.0 ? realtime - s.started : 0.0,
		s.packets, s.cmds, s.drops, s.latzero, s.subinterval, s.synth_ms, s.ignorecmd_hits,
		s.latency_n ? s.latency_sum / s.latency_n * 1000.0 : 0.0,
		s.latency_max * 1000.0,
		s.jitter_n ? s.jitter_sum / s.jitter_n * 1000.0 : 0.0,
		s.loss_n ? s.loss_sum / s.loss_n : 0.0,
		s.loss_max);
}

void KTP_NetClientBegin(int slot, double now)
{
	if (slot < 0 || slot >= MAX_CLIENTS)
		return;

	Q_memset(&g_ktp_net_client[slot], 0, sizeof(g_ktp_net_client[slot]));
	g_ktp_net_client[slot].started = now;
}

void KTP_NetClientSampleMove(int slot, qboolean proxy, const usercmd_t *cmds, int numcmds, uint32 dropped, double now)
{
	if (!KTP_NetSlotUsable(slot, proxy))
		return;

	ktp_net_client_t *c = &g_ktp_net_client[slot];
	++c->packets;
	c->drops += dropped;
	for (int i = 0; i < numcmds; i++)
	{
		++c->cmds;
		++c->msec_hist[cmds[i].msec];	// msec is a byte: always inside the 256 bins
	}
	if (c->last_move > 0.0)
	{
		double gap_ms = (now - c->last_move) * 1000.0;
		int bin = gap_ms < 0.0 ? 0 : (gap_ms >= KTP_NET_HIST_N - 1 ? KTP_NET_HIST_N - 1 : (int)(gap_ms + 0.5));
		++c->arrival_hist[bin];
		uint32 exact = gap_ms < 0.0 ? 0 : (gap_ms >= KTP_NET_GAP_MAX_MS ? KTP_NET_GAP_MAX_MS : (uint32)(gap_ms + 0.5));
		if (exact > c->gap_max_ms)
			c->gap_max_ms = exact;
		if (exact >= KTP_NET_STALL_MS)
			++c->stalls;
	}
	c->last_move = now;
}

// Every packet, not only moves: the ack rides each one. The gap runs from first arrival to
// first arrival of successive new acks, so a client sending 250 pps resolves it to ~4 ms.
void KTP_NetClientSampleAck(int slot, qboolean proxy, int ack, double now)
{
	if (!KTP_NetSlotUsable(slot, proxy))
		return;

	ktp_net_client_t *c = &g_ktp_net_client[slot];
	if (c->ack_at > 0.0 && ack == c->ack)
		return;
	if (c->ack_at > 0.0)
	{
		double gap_ms = (now - c->ack_at) * 1000.0;
		int bin = gap_ms < 0.0 ? 0 : (gap_ms >= KTP_NET_HIST_N - 1 ? KTP_NET_HIST_N - 1 : (int)(gap_ms + 0.5));
		++c->ack_hist[bin];
		++c->acks;
		uint32 exact = gap_ms < 0.0 ? 0 : (gap_ms >= KTP_NET_GAP_MAX_MS ? KTP_NET_GAP_MAX_MS : (uint32)(gap_ms + 0.5));
		if (exact > c->ack_max_ms)
			c->ack_max_ms = exact;
		if (exact >= KTP_NET_ACK_LATE_MS)
			++c->ack_late;
	}
	c->ack = ack;
	c->ack_at = now;
}

void KTP_NetClientStaleDelta(int slot, qboolean proxy)
{
	if (!KTP_NetSlotUsable(slot, proxy))
		return;

	++g_ktp_net_client[slot].stale_delta;
}

uint32 KTP_HistPercentile(const uint32 *hist, int n, uint32 total, int pct)
{
	if (total == 0)
		return 0;

	// Rank rounds up so p50 of one sample is that sample, never bin 0.
	uint32 rank = (uint32)(((uint64)total * pct + 99) / 100);
	uint32 seen = 0;
	for (int i = 0; i < n; i++)
	{
		seen += hist[i];
		if (seen >= rank)
			return (uint32)i;
	}
	return (uint32)(n - 1);
}

static char g_ktp_net_label_match[64] = "-";
static char g_ktp_net_label_half[16] = "-";
static double g_ktp_net_label_at = -1.0e9;

void KTP_NetFlushRemember(const char *match, const char *half, double now)
{
	Q_strncpy(g_ktp_net_label_match, match ? match : "-", sizeof(g_ktp_net_label_match) - 1);
	g_ktp_net_label_match[sizeof(g_ktp_net_label_match) - 1] = '\0';
	Q_strncpy(g_ktp_net_label_half, half ? half : "-", sizeof(g_ktp_net_label_half) - 1);
	g_ktp_net_label_half[sizeof(g_ktp_net_label_half) - 1] = '\0';
	g_ktp_net_label_at = now;
}

void KTP_NetFlushLabel(double now, const char **match, const char **half)
{
	bool fresh = now - g_ktp_net_label_at <= KTP_NET_LABEL_FRESH_S;
	*match = fresh ? g_ktp_net_label_match : "-";
	*half = fresh ? g_ktp_net_label_half : "-";
}

void KTP_NetClientEmitAll(const char *match, const char *half, double now)
{
	for (int slot = 0; slot < g_psvs.maxclients; slot++)
		KTP_NetClientEmitOne(slot, match, half, NULL, now);
}

// KTP: a disconnect used to lose the slice it interrupted -- the reconnect's KTP_NetClientBegin
// restarted the slot and nothing printed, so the seconds before a drop, the ones a player who
// was dropped complains about, never reached the table (measured 2026-10-25: baron's three
// sessions peaked at 1.1-1.5 s latency, none of it in any slice). Printed here under the label of
// the live half, or "-" outside one.
// A session or a slice ending says a connection ended, not why: on 2026-10-25 seven players left
// NY1 inside 30 s with no drop and no latency spike (the match breaking up), indistinguishable
// from timeouts without this. The reason is the last field, so it may contain spaces.
void KTP_NetSanitizeReason(const char *in, char *out, int outlen)
{
	int i = 0;
	for (; in && in[i] && i < outlen - 1; i++)
		out[i] = (in[i] >= 32 && in[i] < 127) ? in[i] : '?';
	out[i] = '\0';
}

void KTP_NetClientEmitDisconnect(client_t *cl, const char *reason, double now)
{
	const char *match, *half;
	char end[96];
	if (!g_ktp_profiling_enabled || ktp_profile_net.value == 0.0f)
		return;
	KTP_NetFlushLabel(now, &match, &half);
	Q_strcpy(end, "disconnect reason=");
	KTP_NetSanitizeReason(reason ? reason : "", end + 18, sizeof(end) - 18);
	KTP_NetClientEmitOne(cl - g_psvs.clients, match, half, end, now);
}

// A timing-out client has no packets, so requiring them hid the slices before a drop and its end=disconnect.
qboolean KTP_NetClientSliceWanted(const client_t *cl)
{
	return cl->connected && !cl->proxy && !cl->fakeclient;
}

void KTP_NetClientEmitOne(int slot, const char *match, const char *half, const char *end, double now)
{
	if (slot < 0 || slot >= g_psvs.maxclients)
		return;
	{
		client_t *cl = &g_psvs.clients[slot];
		ktp_net_client_t *c = &g_ktp_net_client[slot];
		// connected, not active: the match plugin flushes at half end, and by the time the
		// buffered command runs the level change has already inactivated every client. Gating
		// on active printed nothing while the reset below still ran -- each half was discarded
		// (measured 2026-10-24, 1.3-7116-NY1: prelive slices only, half-2 prelive spanning 74 s).
		if (KTP_NetClientSliceWanted(cl))
		{
			uint32 msec_max = 0, arrivals = 0;
			for (int i = 0; i < KTP_NET_HIST_N; i++)
			{
				if (c->msec_hist[i])
					msec_max = i;
				arrivals += c->arrival_hist[i];
			}
			double span = c->started > 0.0 ? now - c->started : 0.0;
			Log_Printf("[KTP_PROFILE] net_client: client=%d(%s) steamid=%s match=%s half=%s span=%.0fs pkts=%u cmds=%u drops=%u pps=%.1f cmds_pkt=%.2f msec_p50=%u msec_p95=%u msec_max=%u arr_p50=%u arr_p95=%u arr_max=%u interp_cap=%u interp_floor=%u stale_delta=%u stalls=%u ack_p50=%u ack_p95=%u ack_p99=%u ack_max=%u ack_late=%u%s%s\n",
				slot, cl->name, SV_GetClientIDString(cl), match, half, span,
				c->packets, c->cmds, c->drops,
				span > 0.0 ? c->packets / span : 0.0,
				c->packets ? (double)c->cmds / c->packets : 0.0,
				KTP_HistPercentile(c->msec_hist, KTP_NET_HIST_N, c->cmds, 50),
				KTP_HistPercentile(c->msec_hist, KTP_NET_HIST_N, c->cmds, 95),
				msec_max,
				KTP_HistPercentile(c->arrival_hist, KTP_NET_HIST_N, arrivals, 50),
				KTP_HistPercentile(c->arrival_hist, KTP_NET_HIST_N, arrivals, 95),
				c->gap_max_ms,	// exact, not the histogram's last bin: a long stall reads as itself
				c->interp_cap, c->interp_floor, c->stale_delta, c->stalls,
				KTP_HistPercentile(c->ack_hist, KTP_NET_HIST_N, c->acks, 50),
				KTP_HistPercentile(c->ack_hist, KTP_NET_HIST_N, c->acks, 95),
				KTP_HistPercentile(c->ack_hist, KTP_NET_HIST_N, c->acks, 99),
				c->ack_max_ms, c->ack_late,
				// Appended, never inserted: the aggregator's parser is not end-anchored. stalls and
				// ack_* sit before end= because reason= is the last field by contract (it may hold spaces).
				end ? " end=" : "", end ? end : "");
		}
		// Every slot restarts, populated or not, so the next half never inherits a gap sample.
		KTP_NetClientBegin(slot, now);
	}
}

// ktp_net_flush [match] [half] -- a match plugin closes the per-client slice at half end.
void KTP_NetFlush_f(void)
{
	if (!g_ktp_profiling_enabled || ktp_profile_net.value == 0.0f)
		return;

	const char *match = Cmd_Argc() > 1 ? Cmd_Argv(1) : "-";
	const char *half = Cmd_Argc() > 2 ? Cmd_Argv(2) : "-";
	KTP_NetFlushRemember(match, half, realtime);
	KTP_NetClientEmitAll(match, half, realtime);
}

// ktp_net_label [match] [half] -- relabels the open slice without closing it, so a disconnect
// before the next flush is filed under the half it happened in. "-" clears it after a half ends.
void KTP_NetLabel_f(void)
{
	if (!g_ktp_profiling_enabled || ktp_profile_net.value == 0.0f)
		return;

	const char *match = Cmd_Argc() > 1 ? Cmd_Argv(1) : "-";
	const char *half = Cmd_Argc() > 2 ? Cmd_Argv(2) : "-";
	KTP_NetFlushRemember(match, half, realtime);
}

// KTP: true while clients have been sent svc_setpause 1 and not yet 0.
static bool s_ktp_pause_notice_sent = false;
// KTP: a pause episode runs from the pause broadcast to the unpause broadcast.
static bool s_ktp_pause_episode_open = false;
static bool s_ktp_pause_episode_silent = false;

// KTP: g_psv.paused is cleared for the body of a paused frame, so it alone answers
// false inside the paused-HUD hook and the send path.
qboolean SV_KtpIsPaused(void)
{
	return (g_psv.paused || g_ktp_temporary_unpause) ? TRUE : FALSE;
}

// KTP: a client spawning mid-pause gets the notice the others were sent, so a
// silent pause stays silent for it too.
qboolean SV_KtpSpawnNeedsPauseNotice(void)
{
	return (SV_KtpIsPaused() && s_ktp_pause_notice_sent) ? TRUE : FALSE;
}

// KTP: for a pause state change that tells no client, so the next pause
// starts a new episode and a joiner is not told about one that ended.
void SV_KtpPauseEpisodeReset(void)
{
	s_ktp_pause_episode_open = false;
	s_ktp_pause_notice_sent = false;
}

// KTP: Helper function to broadcast pause state to clients
// Respects ktp_silent_pause cvar - if enabled, skips sending svc_setpause
void SV_BroadcastPauseState(qboolean paused)
{
	// Latch the silent mode per pause episode: the unpause must mirror
	// whatever the pause sent. Reading the cvar fresh on unpause, or on a
	// repeated pause call, lets a mid-episode flip strand clients on the
	// PAUSED overlay (loud pause, silent unpause) or send a stray svc_setpause 0.
	if (paused && !s_ktp_pause_episode_open)
		s_ktp_pause_episode_silent = (ktp_silent_pause.value != 0.0f);
	s_ktp_pause_episode_open = (paused != FALSE);

	if (s_ktp_pause_episode_silent)
	{
		s_ktp_pause_notice_sent = false;
		Con_DPrintf("[KTP] Silent pause active - skipping svc_setpause broadcast (paused=%d)\n", paused);
		return;
	}

	s_ktp_pause_notice_sent = (paused != FALSE);

#ifdef REHLDS_FIXES
	for (int i = 0; i < g_psvs.maxclients; i++)
	{
		if (g_psvs.clients[i].fakeclient)
			continue;
		if (!g_psvs.clients[i].connected)
			continue;

		MSG_WriteByte(&g_psvs.clients[i].netchan.message, svc_setpause);
		MSG_WriteByte(&g_psvs.clients[i].netchan.message, paused);
	}
#else // REHLDS_FIXES
	MSG_WriteByte(&g_psv.reliable_datagram, svc_setpause);
	MSG_WriteByte(&g_psv.reliable_datagram, paused);
#endif // REHLDS_FIXES
}

void hostname_hook_callback(cvar_t *cvar)
{
	int i;
	client_t *client = NULL;

	if (!Host_IsServerActive())
		return;

	// Always update the serverinfo string (for new connections)
	Info_SetValueForKey(Info_Serverinfo(), "hostname", cvar->string, MAX_INFO_STRING);

	// Only broadcast if explicitly enabled by AMXX
	if (ktp_hostname_broadcast.value == 0.0f)
	{
		Con_DPrintf("KTP: hostname changed to '%s' (no broadcast)\n", cvar->string);
		return;
	}

	Con_DPrintf("KTP: hostname changed to '%s', broadcasting to all clients\n", cvar->string);

	// Send full serverinfo to each connected client
	for (i = 0; i < g_psvs.maxclients; i++)
	{
		client = &g_psvs.clients[i];

		if (!client->fakeclient && (client->active || client->spawned || client->connected))
		{
			// This triggers full client reinitialization (respawn + MOTD)
			// AMXX should block MOTD and restore player state
			SV_SendServerinfo(&client->netchan.message, client);
		}
	}

	// Auto-disable after broadcast (one-shot)
	Cvar_DirectSet(&ktp_hostname_broadcast, "0");
}

void SV_BanId_f(void)
{
	// KTP: Block banid command - require connected player via AMX plugin
	// This prevents untraceable RCON/console bans. Use .ban in-game.
	Con_Printf("Ban command disabled. Use .ban in-game (requires admin flag).\n");

	// Log the blocked attempt
	const char* blocked_args = Cmd_Args();
	Con_Printf("Blocked ban attempt: banid %s\n", blocked_args ? blocked_args : "");
	return;

	// Original code follows (unreachable) ---
	char szreason[256];
	char idstring[64];

	if (Cmd_Argc() < 3 || Cmd_Argc() > 8)
	{
		Con_Printf("Usage:  banid <minutes> <uniqueid or #userid> { kick }\n");
		Con_Printf("Use 0 minutes for permanent\n");
		return;
	}

	float banTime = Q_atof(Cmd_Argv(1));
	if (banTime < 0.01f)
		banTime = 0.0f;

	Q_strncpy(idstring, Cmd_Argv(2), sizeof(idstring));
	idstring[63] = 0;

	qboolean bKick;
	if (Cmd_Argc() > 3 && !Q_stricmp(Cmd_Argv(Cmd_Argc() - 1), "kick"))
		bKick = TRUE;
	else
		bKick = FALSE;

	USERID_t *id = NULL;
	if (idstring[0] == '#')
	{
		int search;
		if (Q_strlen(idstring) == 1)
		{
			if (Cmd_Argc() < 3)
			{
				Con_Printf("Insufficient arguments to banid\n");
				return;
			}
			search = Q_atoi(Cmd_Argv(3));
		}
		else
			search = Q_atoi(&idstring[1]);

		for (int i = 0; i < g_psvs.maxclients; i++)
		{
			client_t *cl = &g_psvs.clients[i];
			if ((!cl->active && !cl->connected && !cl->spawned) || cl->fakeclient)
				continue;

			if (cl->userid == search)
			{
				id = &cl->network_userid;
				break;
			}
		}
		if (id == NULL)
		{
			Con_Printf("%s:  Couldn't find #userid %u\n", __func__, search);
			return;
		}
	}
	else
	{
		if (!Q_strnicmp(idstring, "STEAM_", 6) || !Q_strnicmp(idstring, "VALVE_", 6))
		{
			Q_snprintf(idstring, sizeof(idstring) - 1, "%s:%s:%s", Cmd_Argv(2), Cmd_Argv(4), Cmd_Argv(6));
			idstring[63] = 0;
		}

		for (int i = 0; i < g_psvs.maxclients; i++)
		{
			client_t *cl = &g_psvs.clients[i];
			if (cl->fakeclient)
				continue;

			if (!cl->active && !cl->connected && !cl->spawned)
				continue;

			if (!Q_stricmp(SV_GetClientIDString(cl), idstring))
			{
				id = &cl->network_userid;
				break;
			}
		}
		if (id == NULL)
			id = SV_StringToUserID(idstring);

		if (id == NULL)
		{
			Con_Printf("%s:  Couldn't resolve uniqueid %s.\n", __func__, idstring);
			Con_Printf("Usage:  banid <minutes> <uniqueid or #userid> { kick }\n");
			Con_Printf("Use 0 minutes for permanent\n");
			return;
		}
	}

	int i = 0;
	for (i = 0; i < numuserfilters; i++)
	{
		if (SV_CompareUserID(&userfilters[i].userid, id))
			break;
	}

	if (i >= numuserfilters)
	{
		if (numuserfilters >= MAX_USERFILTERS)
		{
			Con_Printf("%s:  User filter list is full\n", __func__);
			return;
		}
		numuserfilters++;
	}

	userfilters[i].banTime = banTime;
	userfilters[i].banEndTime = (banTime == 0.0f) ? 0.0f : banTime * 60.0f + realtime;

	// give 3-rd party plugins a chance to serialize ID
	g_RehldsHookchains.m_SerializeSteamId.callChain(SV_SerializeSteamid, id, &userfilters[i].userid);

	if (banTime == 0.0f)
		Q_sprintf(szreason, "permanently");
	else
		Q_snprintf(szreason, sizeof(szreason), "for %.2f minutes", banTime);

	const char *pszCmdGiver;
	if (cmd_source == src_command)
	{
#ifndef SWDS
		pszCmdGiver = (g_pcls.state != ca_dedicated) ? cv_name.string : "Console";
#else
		pszCmdGiver = "Console";
#endif // SWDS
	}
	else
		pszCmdGiver = host_client->name;

	if (!bKick)
	{
		if (sv_logbans.value != 0.0f)
			Log_Printf("Ban: \"<><%s><>\" was banned \"%s\" by \"%s\"\n", SV_GetIDString(id), szreason, pszCmdGiver);

		return;
	}

	client_t *save = host_client;
	for (int i = 0; i < g_psvs.maxclients; i++)
	{
		client_t *cl = &g_psvs.clients[i];
		if (cl->fakeclient)
			continue;

		if (!cl->active && !cl->connected && !cl->spawned)
			continue;

		if (SV_CompareUserID(&cl->network_userid, id))
		{
			host_client = cl;
			if (sv_logbans.value != 0.0f)
			{
				Log_Printf(
					"Ban: \"%s<%i><%s><>\" was kicked and banned \"%s\" by \"%s\"\n",
					host_client->name, host_client->userid, SV_GetClientIDString(host_client), szreason, pszCmdGiver
					);
			}
			SV_ClientPrintf("You have been kicked and banned %s by the server op.\n", szreason);
#ifdef REHLDS_FIXES
			SV_DropClient(host_client, FALSE, "Kicked and banned %s", szreason);
#else // REHLDS_FIXES
			SV_DropClient(host_client, FALSE, "Kicked and banned");
#endif // REHLDS_FIXES
			break;
		}
	}
	host_client = save;
}

#ifdef REHLDS_FIXES
void ReplaceEscapeSequences(char *str)
{
	size_t len = 0;
	for (size_t i = 0; str[i] != '\0'; i++)
	{
		if (str[i] == '\\')
		{
			switch (str[++i])
			{
			case 't':
				str[len++] = '\t';
				break;
			case 'n':
				str[len++] = '\n';
				break;
			case '\\':
				str[len++] = '\\';
				break;
			// TODO: or ignore it?
			default:
				str[len++] = '\\';
				str[len++] = str[i];
				break;
			}
		}
		else
		{
			str[len++] = str[i];
		}
	}

	str[len] = '\0';
}
#endif // REHLDS_FIXES

void Host_Kick_f(void)
{
	// KTP: Block kick command - require connected player via AMX plugin
	// This prevents untraceable RCON/console kicks. Use .kick in-game.
	Con_Printf("Kick command disabled. Use .kick in-game (requires admin flag).\n");

	// Log the blocked attempt
	const char* blocked_args = Cmd_Args();
	Con_Printf("Blocked kick attempt: kick %s\n", blocked_args ? blocked_args : "");
	return;

	// Original code follows (unreachable) ---
	const char *p;
	char idstring[64];
	int argsStartNum;

	qboolean isSteam = FALSE;
	qboolean found = FALSE;

	if (Cmd_Argc() <= 1)
	{
#ifdef REHLDS_FIXES
		Con_Printf("usage:  kick < name > | < # userid > [reason]\n");
#else
		Con_Printf("usage:  kick < name > | < # userid >\n");
#endif
		return;
	}

	if (cmd_source == src_command)
	{
		if (!g_psv.active)
		{
			Cmd_ForwardToServer();
			return;
		}
	}
	else
	{
		if (host_client->netchan.remote_address.type != NA_LOOPBACK)
		{
			SV_ClientPrintf("You can't 'kick' because you are not a server operator\n");
			return;
		}
	}

	client_t *save = host_client;
	p = Cmd_Argv(1);
	if (p && *p == '#')
	{
		int searchid;
		if (Cmd_Argc() <= 2 || p[1])
		{
			p++;
			argsStartNum = 2;
			searchid = Q_atoi(p);
		}
		else
		{
			searchid = Q_atoi(Cmd_Argv(2));
			p = Cmd_Argv(2);
			argsStartNum = 3;
		}

		Q_strncpy(idstring, p, 63);
		idstring[63] = 0;

		if (!Q_strnicmp(idstring, "STEAM_", 6) || !Q_strnicmp(idstring, "VALVE_", 6))
		{
			Q_snprintf(idstring, 63, "%s:%s:%s", p, Cmd_Argv(argsStartNum + 1), Cmd_Argv(argsStartNum + 3));

			argsStartNum += 4;
			idstring[63] = 0;
			isSteam = 1;
		}

		for (int i = 0; i < g_psvs.maxclients; i++)
		{
			host_client = &g_psvs.clients[i];
			if (!host_client->active && !host_client->connected)
				continue;

			if (searchid && host_client->userid == searchid)
			{
				found = TRUE;
				break;
			}

			if (Q_stricmp(SV_GetClientIDString(host_client), idstring) == 0)
			{
				found = TRUE;
				break;
			}
		}
	}
	else
	{
		for (int i = 0; i < g_psvs.maxclients; i++)
		{
			host_client = &g_psvs.clients[i];
			if (!host_client->active && !host_client->connected)
				continue;

			if (!Q_stricmp(host_client->name, Cmd_Argv(1)))
			{
				found = TRUE;
				break;
			}

		}
		argsStartNum = 2;
	}

	if (found)
	{
		const char *who;
		if (cmd_source == src_command)
		{
#ifndef SWDS
			who = (g_pcls.state != ca_dedicated) ? cv_name.string : "Console";
#else
			who = "Console";
#endif // SWDS
		}
		else
		{
			who = save->name;
		}

		if (host_client->netchan.remote_address.type == NA_LOOPBACK)
		{
			Con_Printf("The local player cannot be kicked!\n");
#ifdef REHLDS_FIXES
			host_client = save;
#endif // REHLDS_FIXES
			return;
		}

		if (Cmd_Argc() > argsStartNum)
		{
			unsigned int dataLen = 0;
			for (int i = 1; i < argsStartNum; i++)
			{
				dataLen += Q_strlen(Cmd_Argv(i)) + 1;
			}

			if (isSteam)
				dataLen -= 4;

			p = Cmd_Args();
			if (dataLen <= Q_strlen(p))
			{
				const char *message = dataLen + p;
				if (message)
				{
#ifdef REHLDS_FIXES
					char reason[256];
					Q_strncpy(reason, message, sizeof(reason) - 1);
					reason[sizeof(reason) - 1] = '\0';
					ReplaceEscapeSequences(reason);
					message = reason;
#endif // REHLDS_FIXES
					SV_ClientPrintf("Kicked by %s: %s\n", who, message);
					Log_Printf(
						"Kick: \"%s<%i><%s><>\" was kicked by \"%s\" (message \"%s\")\n",
						host_client->name, host_client->userid, SV_GetClientIDString(host_client), who,	message
					);
					SV_DropClient(host_client, 0, va("Kicked :%s", message));
					host_client = save;
					return;
				}
			}
		}

		SV_ClientPrintf("Kicked by %s\n", who);
		Log_Printf("Kick: \"%s<%i><%s><>\" was kicked by \"%s\"\n", host_client->name, host_client->userid, SV_GetClientIDString(host_client), who);
		SV_DropClient(host_client, FALSE, "Kicked");
	}
	host_client = save;
}

void SV_RemoveId_f(void)
{
	// KTP: Block removeid command - require connected player via AMX plugin
	// This prevents untraceable RCON/console unbans.
	Con_Printf("Removeid command disabled. Use an in-game admin command.\n");

	// Log the blocked attempt
	const char* blocked_args = Cmd_Args();
	Con_Printf("Blocked removeid attempt: removeid %s\n", blocked_args ? blocked_args : "");
	return;

	// Original code follows (unreachable) ---
	if (Cmd_Argc() != 2 && Cmd_Argc() != 6)
	{
		Con_Printf("Usage:  removeid <uniqueid | #slotnumber>\n");
		return;
	}

#ifdef REHLDS_FIXES
	const char* idstring = Cmd_Args();
#else
	char idstring[64];
	Q_strncpy(idstring, Cmd_Argv(1), sizeof(idstring) - 1);
	idstring[sizeof(idstring) - 1] = 0;
#endif

	if (!idstring[0])
	{
		Con_Printf("%s:  Id string is empty!\n", __func__);
		return;
	}

	if (idstring[0] == '#')
	{
		int slot = Q_atoi(&idstring[1]);
		if (slot <= 0 || slot > numuserfilters)
		{
			Con_Printf("%s:  invalid slot #%i\n", __func__, slot);
			return;
		}
		slot--;

		USERID_t id = userfilters[slot].userid;

#ifdef REHLDS_FIXES
		// memmove must support zero num
		Q_memmove(&userfilters[slot], &userfilters[slot + 1], (numuserfilters - (slot + 1)) * sizeof(userfilter_t));
#else // REHLDS_FIXES
		if (slot + 1 < numuserfilters)
			Q_memcpy(&userfilters[slot], &userfilters[slot + 1], (numuserfilters - (slot + 1)) * sizeof(userfilter_t));
#endif // REHLDS_FIXES

		numuserfilters--;
		Con_Printf("UserID filter removed for %s, id %s\n", idstring, SV_GetIDString(&id));
	}
	else
	{
#ifdef REHLDS_FIXES
		// Wanna use Mem_Strdup, but it is a heap allocation and need properly free (after Con_Printf and before return, in two places)
		char _idstring[64]; // TODO: create a constant for 64 magic number
		idstring = Q_strcpy(_idstring, SV_GetIDString(SV_StringToUserID(idstring)));
#else
		if (!Q_strnicmp(idstring, "STEAM_", 6) || !Q_strnicmp(idstring, "VALVE_", 6))
		{
			Q_snprintf(idstring, sizeof(idstring) - 1, "%s:%s:%s", Cmd_Argv(1), Cmd_Argv(3), Cmd_Argv(5));
			idstring[63] = 0;
		}
#endif // REHLDS_FIXES

		for (int i = 0; i < numuserfilters; i++)
		{
			if (!Q_stricmp(SV_GetIDString(&userfilters[i].userid), idstring))
			{
#ifdef REHLDS_FIXES
				// memmove must support zero num
				Q_memmove(&userfilters[i], &userfilters[i + 1], (numuserfilters - (i + 1)) * sizeof(userfilter_t));
#else // REHLDS_FIXES
				if (i + 1 < numuserfilters)
					Q_memcpy(&userfilters[i], &userfilters[i + 1], (numuserfilters - (i + 1)) * sizeof(userfilter_t));
#endif // REHLDS_FIXES

				numuserfilters--;
				Con_Printf("UserID filter removed for %s\n", idstring);
				return;
			}
		}

		Con_Printf("removeid: couldn't find %s\n", idstring);
	}
}

void SV_WriteId_f(void)
{
	if (bannedcfgfile.string[0] == '/' ||
		Q_strstr(bannedcfgfile.string, ":") ||
		Q_strstr(bannedcfgfile.string, "..") ||
		Q_strstr(bannedcfgfile.string, "\\"))
	{
		Con_Printf("Couldn't open %s (contains illegal characters).\n", bannedcfgfile.string);
		return;
	}

	char name[MAX_PATH];
	Q_strlcpy(name, bannedcfgfile.string);
	COM_DefaultExtension(name, ".cfg");

	const char *pszFileExt = COM_FileExtension(name);
	if (Q_stricmp(pszFileExt, "cfg") != 0)
	{
		Con_Printf("Couldn't open %s (wrong file extension, must be .cfg).\n", name);
		return;
	}

	Con_Printf("Writing %s.\n", name);

	FILE *f = FS_Open(name, "wt");
	if (!f)
	{
		Con_Printf("Couldn't open %s\n", name);
		return;
	}

	for (int i = 0; i < numuserfilters; i++)
	{
		if (userfilters[i].banTime != 0.0f)
			continue;

		FS_FPrintf(f, "banid 0.0 %s\n", SV_GetIDString(&userfilters[i].userid));
	}

	FS_Close(f);
}

void SV_ListId_f(void)
{
	if (numuserfilters <= 0)
	{
		Con_Printf("UserID filter list: empty\n");
		return;
	}

	Con_Printf("UserID filter list: %i entries\n", numuserfilters);
	for (int i = 0; i < numuserfilters; i++)
	{
		if (userfilters[i].banTime == 0.0f)
		{
			Con_Printf("%i %s : permanent\n", i+1, SV_GetIDString(&userfilters[i].userid));
		}
		else
		{
			Con_Printf("%i %s : %.3f min\n", i+1, SV_GetIDString(&userfilters[i].userid), userfilters[i].banTime);
		}
	}
}

// RH-02: ban mechanism, callable without going through the console command. The
// console path is policy-blocked below; the engine's own protections must not be.
void SV_AddIPFilterInternal(float banTime, const ipfilter_t &tempFilter, bool sweepClients)
{
	int i = 0;
	for (; i < numipfilters; i++)
	{
		if (ipfilters[i].mask == tempFilter.mask && ipfilters[i].compare.u32 == tempFilter.compare.u32)
		{
			ipfilters[i].banTime = banTime;
			ipfilters[i].banEndTime = (banTime == 0.0f) ? 0.0f : banTime * 60.0f + realtime;
#ifdef REHLDS_FIXES
			ipfilters[i].cidr = tempFilter.cidr;
#endif // REHLDS_FIXES
			return;
		}
	}

	if (numipfilters >= MAX_IPFILTERS)
	{
		Con_Printf("IP filter list is full\n");
		return;
	}

	++numipfilters;
	if (banTime < 0.0099999998f)
		banTime = 0.0f;

	ipfilters[i].banTime = banTime;
	ipfilters[i].compare = tempFilter.compare;
	ipfilters[i].banEndTime = (banTime == 0.0f) ? 0.0f : banTime * 60.0f + realtime;
	ipfilters[i].mask = tempFilter.mask;
#ifdef REHLDS_FIXES
	ipfilters[i].cidr = tempFilter.cidr;
#endif // REHLDS_FIXES

#ifdef REHLDS_FIXES
	char reason[32];
	if (banTime == 0.0f)
		Q_strcpy(reason, "permanently");
	else
		Q_sprintf(reason, "for %g minutes", banTime);
#endif // REHLDS_FIXES

	if (!sweepClients)
		return;

	// The sweep writes the globals host_client and net_from (SV_FilterPacket reads net_from),
	// so save and restore them. Callers that reach here mid-packet -- SV_Rcon aliases the
	// global as net_from_ -- would otherwise redirect their reply and their audit line to
	// whichever player happened to occupy the last swept slot.
	client_t *savedHostClient = host_client;
	netadr_t savedNetFrom = net_from;

	for (int j = 0; j < g_psvs.maxclients; j++)
	{
		host_client = &g_psvs.clients[j];
		if (!host_client->connected || !host_client->active || !host_client->spawned || host_client->fakeclient)
			continue;

		Q_memcpy(&net_from, &host_client->netchan.remote_address, sizeof(net_from));
		if (SV_FilterPacket())
		{
#ifdef REHLDS_FIXES
			SV_ClientPrintf("The server operator has added you to banned list %s\n", reason);
			SV_DropClient(host_client, 0, "Added to banned list %s", reason);
#else // REHLDS_FIXES
			SV_ClientPrintf("The server operator has added you to banned list\n");
			SV_DropClient(host_client, 0, "Added to banned list");
#endif // REHLDS_FIXES
		}
	}

	// Restored after the loop, not around each drop: the REHLDS_FIXES msg_readcount guard in
	// SV_DropClient_internal keys off host_client == the client being dropped.
	host_client = savedHostClient;
	net_from = savedNetFrom;
}

// RH-02: what the engine's own protections call instead of Cbuf_AddText("addip ..."),
// which routed them through the policy-blocked console command and silently did nothing.
void SV_AutoBanAddress(float banMinutes, const netadr_t &adr)
{
	netadr_t adrCopy = adr;
	const char *adrStr = NET_BaseAdrToString(adrCopy);

	ipfilter_t filter;
	if (!StringToFilter(adrStr, &filter))
		return;

	// No client sweep: every caller drops its own offender, and an rcon prober is not a
	// client at all. Sweeping here would also clobber host_client/net_from mid-packet.
	SV_AddIPFilterInternal(banMinutes, filter, false);

	// These protections were inert for months; a permanent ban with no durable record is
	// how that becomes "the data server randomly stopped working".
	Log_Printf("[KTP_AUTOBAN] addr=%s minutes=%g\n", adrStr, banMinutes);
}

void SV_AddIP_f(void)
{
	// KTP: Block addip command - require connected player via AMX plugin
	// This prevents untraceable RCON/console IP bans.
	Con_Printf("Addip command disabled. Use .ban in-game (requires admin flag).\n");

	// Log the blocked attempt
	const char* blocked_args = Cmd_Args();
	Con_Printf("Blocked addip attempt: addip %s\n", blocked_args ? blocked_args : "");
	return;

	// Original code follows (unreachable) ---
	if (Cmd_Argc() != 3)
	{
#ifdef REHLDS_FIXES
		Con_Printf("Usage: addip <minutes> <ipaddress>\n"
				   "       addip <minutes> <ipaddress/CIDR>\n"
				   "Use 0 minutes for permanent\n"
				   "ipaddress A.B.C.D/24 is equivalent to A.B.C.0 and A.B.C\n");
#else // REHLDS_FIXES
		Con_Printf("Usage: addip <minutes> <ipaddress>\nUse 0 minutes for permanent\n");
#endif // REHLDS_FIXES
		return;
	}

#ifdef REHLDS_FIXES
	const char *strBanTime = Cmd_Argv(1);
	size_t dotCount = 0;

	for (size_t i = 0; strBanTime[i] != '\0'; i++)
	{
		if (strBanTime[i] == '.')
			dotCount++;
	}

	if (dotCount > 1)
	{
		Con_Printf("Invalid ban time! May be you mixed up ip address and ban time?\nUsage: addip <minutes> <ipaddress>\nUse 0 minutes for permanent\n");
		return;
	}
#endif // REHLDS_FIXES

	float banTime = Q_atof(Cmd_Argv(1));
	ipfilter_t tempFilter;
	if (!StringToFilter(Cmd_Argv(2), &tempFilter))
	{
		Con_Printf("Invalid IP address!\nUsage: addip <minutes> <ipaddress>\nUse 0 minutes for permanent\n");
		return;
	}

	// Mechanism lives in SV_AddIPFilterInternal so a fix cannot land in only one copy.
	SV_AddIPFilterInternal(banTime, tempFilter, true);
}

void SV_RemoveIP_f(void)
{
	// KTP: Block removeip command - require connected player via AMX plugin
	// This prevents untraceable RCON/console IP unbans.
	Con_Printf("Removeip command disabled. Use an in-game admin command.\n");

	// Log the blocked attempt
	const char* blocked_args = Cmd_Args();
	Con_Printf("Blocked removeip attempt: removeip %s\n", blocked_args ? blocked_args : "");
	return;

	// Original code follows (unreachable) ---
#ifdef REHLDS_FIXES
	int argCount = Cmd_Argc();
	if (argCount != 2 && argCount != 3)
	{
		Con_Printf("Usage: removeip <ipaddress> {removeAll}\n"
				   "removeip <ipaddress/CIDR> {removeAll}\n"
				   "Use removeAll to delete all ip filters which ipaddress or ipaddress/CIDR includes\n");

		return;
	}
#endif // REHLDS_FIXES

	ipfilter_t f;

	if (!StringToFilter(Cmd_Argv(1), &f))
	{
#ifdef REHLDS_FIXES
		Con_Printf("Invalid IP address\n"
				   "Usage: removeip <ipaddress> {removeAll}\n"
				   "       removeip <ipaddress/CIDR> {removeAll}\n"
				   "Use removeAll to delete all ip filters which ipaddress or ipaddress/CIDR includes\n");
#endif // REHLDS_FIXES

		return;
	}

#ifdef REHLDS_FIXES
	bool found = false;
#endif // REHLDS_FIXES

	for (int i = 0; i < numipfilters; i++)
	{
#ifdef REHLDS_FIXES
		if ((argCount == 2 && ipfilters[i].mask == f.mask && ipfilters[i].compare.u32 == f.compare.u32)
		 || (argCount == 3 && IsFilterIncludesAnotherFilter(f, ipfilters[i])))
#else // REHLDS_FIXES
		if (ipfilters[i].mask == f.mask && ipfilters[i].compare.u32 == f.compare.u32)
#endif // REHLDS_FIXES
		{
			if (i + 1 < numipfilters)
				Q_memmove(&ipfilters[i], &ipfilters[i + 1], (numipfilters - (i + 1)) * sizeof(ipfilter_t));
			numipfilters--;
			ipfilters[numipfilters].banTime = 0.0f;
			ipfilters[numipfilters].banEndTime = 0.0f;
			ipfilters[numipfilters].compare.u32 = 0;
			ipfilters[numipfilters].mask = 0;
#ifdef REHLDS_FIXES
			found = true;
			--i;

			if (argCount == 2)
				break;
#else // REHLDS_FIXES
			Con_Printf("IP filter removed.\n");

			return;
#endif // REHLDS_FIXES
		}
	}
#ifdef REHLDS_FIXES
	if (found)
		Con_Printf("IP filter removed.\n");
	else
#endif // REHLDS_FIXES
	{
		Con_Printf("removeip: couldn't find %s.\n", Cmd_Argv(1));
	}
}

void SV_ListIP_f(void)
{
	if (numipfilters <= 0)
	{
		Con_Printf("IP filter list: empty\n");
		return;
	}

#ifdef REHLDS_FIXES
	bool isNew = Cmd_Argc() == 2;
	bool searchByFilter = isNew && isdigit(Cmd_Argv(1)[0]);
	ipfilter_t filter;

	if (searchByFilter)
	{
		if (!StringToFilter(Cmd_Argv(1), &filter))
			return;

		Con_Printf("IP filter list for %s:\n", Cmd_Argv(1));
	}
	else
#endif // REHLDS_FIXES
	{
		Con_Printf("IP filter list:\n");
	}

	for (int i = 0; i < numipfilters; i++)
	{
		uint8* b = ipfilters[i].compare.octets;
#ifdef REHLDS_FIXES
		if (isNew)
		{
			if (!searchByFilter || IsFilterIncludesAnotherFilter(filter, ipfilters[i]))
			{
				char strFilter[32];
				FilterToString(ipfilters[i], strFilter);

				if (ipfilters[i].banTime == 0.0f)
					Con_Printf("%-18s : permanent\n", strFilter);
				else
					Con_Printf("%-18s : %g min\n", strFilter, ipfilters[i].banTime);
			}
		}
		else if (CanBeWrittenWithoutCIDR(ipfilters[i]))
#endif // REHLDS_FIXES
		{
			if (ipfilters[i].banTime == 0.0f)
				Con_Printf("%3i.%3i.%3i.%3i : permanent\n", b[0], b[1], b[2], b[3]);
			else
				Con_Printf("%3i.%3i.%3i.%3i : %.3f min\n", b[0], b[1], b[2], b[3], ipfilters[i].banTime);
		}
	}
}

void SV_WriteIP_f(void)
{
	char name[MAX_PATH];
#ifdef REHLDS_FIXES
	Q_snprintf(name, MAX_PATH, "%s", listipcfgfile.string);
#else
	Q_snprintf(name, MAX_PATH, "listip.cfg");
#endif
	Con_Printf("Writing %s.\n", name);

	FILE *f = FS_Open(name, "wb");
	if (!f)
	{
		Con_Printf("Couldn't open %s\n", name);
		return;
	}

	for (int i = 0; i < numipfilters; i++)
	{
		if (ipfilters[i].banTime != 0.0f)
			continue;

#ifdef REHLDS_FIXES
		char strFilter[32];
		FilterToString(ipfilters[i], strFilter);

		FS_FPrintf(f, "addip 0 %s\n", strFilter);
#else // REHLDS_FIXES
		uint8 *b = ipfilters[i].compare.octets;
		FS_FPrintf(f, "addip 0.0 %i.%i.%i.%i\n", b[0], b[1], b[2], b[3]);
#endif // REHLDS_FIXES
	}
	FS_Close(f);
}

void SV_KickPlayer(int nPlayerSlot, int nReason)
{
	if (nPlayerSlot < 0 || nPlayerSlot >= g_psvs.maxclients)
		return;

	client_t * client = &g_psvs.clients[nPlayerSlot];
	if (!client->connected || !g_psvs.isSecure)
		return;

	USERID_t id;
	Q_memcpy(&id, &client->network_userid, sizeof(id));

	Log_Printf("Secure: \"%s<%i><%s><>\" was detected cheating and dropped from the server.\n", client->name, client->userid, SV_GetIDString(&id), nReason);

	char rgchT[1024];
	rgchT[0] = svc_print;
	Q_sprintf(
		&rgchT[1],
		"\n********************************************\nYou have been automatically disconnected\nfrom this secure server because an illegal\ncheat was detected on your computer.\nRepeat violators may be permanently banned\nfrom all secure servers.\n\nFor help cleaning your system of cheats, visit:\nhttp://www.counter-strike.net/cheat.html\n********************************************\n\n"
	);
	Netchan_Transmit(&g_psvs.clients[nPlayerSlot].netchan, Q_strlen(rgchT) + 1, (byte *)rgchT);

	Q_sprintf(rgchT, "%s was automatically disconnected\nfrom this secure server.\n", client->name);
	for (int i = 0; i < g_psvs.maxclients; i++)
	{
		if (g_psvs.clients[i].fakeclient)
			continue;

		if (!g_psvs.clients[i].active && !g_psvs.clients[i].spawned)
			continue;

		MSG_WriteByte(&g_psvs.clients[i].netchan.message, svc_centerprint);
		MSG_WriteString(&g_psvs.clients[i].netchan.message, rgchT);
	}

	SV_DropClient(&g_psvs.clients[nPlayerSlot], FALSE, "Automatically dropped by cheat detector");
}

// KTP: Internal implementation of SV_InactivateClients
void SV_InactivateClients_internal(void)
{
	int i;
	client_t *cl;
	for (i = 0, cl = g_psvs.clients; i < g_psvs.maxclients; i++, cl++)
	{
		if (!cl->active && !cl->connected && !cl->spawned)
			continue;

		if (cl->fakeclient)
			SV_DropClient(cl, FALSE, "Dropping fakeclient on level change");
		else
		{
			cl->active = FALSE;
			cl->connected = TRUE;
			cl->spawned = FALSE;
			cl->fully_connected = FALSE;
			cl->hasusrmsgs = FALSE;
			cl->m_bSentNewResponse = FALSE;

			SZ_Clear(&cl->netchan.message);
			SZ_Clear(&cl->datagram);

			COM_ClearCustomizationList(&cl->customdata, FALSE);
			Q_memset(cl->physinfo, 0, MAX_PHYSINFO_STRING);
		}
	}
}

// KTP: Hook wrapper for SV_InactivateClients - allows extensions to run plugin_end before map change
void SV_InactivateClients(void)
{
	g_RehldsHookchains.m_SV_InactivateClients.callChain(SV_InactivateClients_internal);
}

void SV_FailDownload(const char *filename)
{
	if (filename && *filename)
	{
		MSG_WriteByte(&host_client->netchan.message, svc_filetxferfailed);
		MSG_WriteString(&host_client->netchan.message, filename);
	}
}

//-----------------------------------------------------------------------------
// Finds a string in another string with a case insensitive test
//-----------------------------------------------------------------------------
/*const char *Q_stristr(const char *pStr, const char *pSearch)
{
	if (!pStr || !pSearch)
		return NULL;

	char const *pLetter = pStr;

	// Check the entire string
	while (*pLetter != 0)
	{
		// Skip over non-matches
		if (tolower(*pLetter) == tolower(*pSearch))
		{
			// Check for match
			char const* pMatch = pLetter + 1;
			char const* pTest = pSearch + 1;
			while (*pTest != 0)
			{
				// We've run off the end; don't bother.
				if (*pMatch == 0)
					return NULL;

				if (tolower(*pMatch) != tolower(*pTest))
					break;

				++pMatch;
				++pTest;
			}

			// Found a match!
			if (*pTest == 0)
				return pLetter;
		}

		++pLetter;
	}

	return NULL;
}*/

qboolean IsSafeFileToDownload(const char *filename)
{
	char *first;
	char *last;

	char lwrfilename[MAX_PATH];

	if (!filename)
		return FALSE;

#ifdef REHLDS_FIXES
	// FIXED: Allow to download customizations
	if (filename[0] == '!')
	{
		return TRUE;
	}
#endif // REHLDS_FIXES

	// Convert to lower case
	Q_strncpy(lwrfilename, filename, ARRAYSIZE(lwrfilename));
#ifdef REHLDS_CHECKS
	lwrfilename[ARRAYSIZE(lwrfilename) - 1] = 0;
#endif
	Q_strlwr(lwrfilename);

	first = Q_strchr(lwrfilename, '.');
#ifdef REHLDS_FIXES
	if(first)
		last = Q_strrchr(first, '.');
	else
		last = nullptr;
#else
	last = Q_strrchr(lwrfilename, '.');
#endif

	if (lwrfilename[0] == '/'
		|| Q_strstr(lwrfilename, "\\")
		|| Q_strstr(lwrfilename, ":")
#ifndef REHLDS_FIXES // Redundant check
		|| Q_strstr(lwrfilename, "..")
#endif
		|| Q_strstr(lwrfilename, "~")
		|| first != last // This and below line make sure that dot count is always equal to one
		|| !first
		|| Q_strlen(first) != 4
		|| Q_strstr(lwrfilename, "halflife.wad")
		|| Q_strstr(lwrfilename, "pak0.pak")
		|| Q_strstr(lwrfilename, "xeno.wad")
#ifdef REHLDS_FIXES
		|| Q_strcmp(first, ".cfg") == 0
		|| Q_strcmp(first, ".lst") == 0
		|| Q_strcmp(first, ".exe") == 0
		|| Q_strcmp(first, ".vbs") == 0
		|| Q_strcmp(first, ".com") == 0
		|| Q_strcmp(first, ".bat") == 0
		|| Q_strcmp(first, ".dll") == 0
		|| Q_strcmp(first, ".ini") == 0
		|| Q_strcmp(first, ".log") == 0
//		|| Q_strcmp(first, ".so") == 0 // We can't get here, because of extension length check
//		|| Q_strcmp(first, ".dylib") == 0
		|| Q_strcmp(first, ".sys") == 0)
#else
		|| Q_strstr(lwrfilename, ".cfg")
		|| Q_strstr(lwrfilename, ".lst")
		|| Q_strstr(lwrfilename, ".exe")
		|| Q_strstr(lwrfilename, ".vbs")
		|| Q_strstr(lwrfilename, ".com")
		|| Q_strstr(lwrfilename, ".bat")
		|| Q_strstr(lwrfilename, ".dll")
		|| Q_strstr(lwrfilename, ".ini")
		|| Q_strstr(lwrfilename, ".log")
		|| Q_strstr(lwrfilename, ".so")
		|| Q_strstr(lwrfilename, ".dylib")
		|| Q_strstr(lwrfilename, ".sys"))
#endif
	{
		return FALSE;
	}
	return TRUE;
}

void SV_BeginFileDownload_f(void)
{
	const char *name;
	char szModuleC[13] = "!ModuleC.dll";

	if (Cmd_Argc() < 2 || cmd_source == src_command)
	{
		return;
	}

	name = Cmd_Argv(1);
	if (!name || !name[0] || (!Q_strncmp(name, szModuleC, 12) && g_psvs.isSecure))
	{
		return;
	}

	if (!IsSafeFileToDownload(name) || sv_allow_download.value == 0.0f)
	{
		SV_FailDownload(name);
		return;
	}

	// Regular downloads
	if (name[0] != '!')
	{
		if (host_client->fully_connected ||
			sv_send_resources.value == 0.0f ||
			(sv_downloadurl.string != NULL && sv_downloadurl.string[0] != 0 && Q_strlen(sv_downloadurl.string) <= 128 && sv_allow_dlfile.value == 0.0f) ||
			Netchan_CreateFileFragments(TRUE, &host_client->netchan, name) == 0)
		{
			SV_FailDownload(name);
			return;
		}
		Netchan_FragSend(&host_client->netchan);
		return;
	}

	// Customizations
	if (Q_strlen(name) != 36 || Q_strnicmp(name, "!MD5", 4) != 0 || sv_send_logos.value == 0.0f)
	{
		SV_FailDownload(name);
		return;
	}

	unsigned char md5[16];
	resource_t custResource;
	unsigned char *pbuf = NULL;
	int size = 0;

	Q_memset(&custResource, 0, sizeof(custResource));
	COM_HexConvert(name + 4, 32, md5);
	if (HPAK_ResourceForHash("custom.hpk", md5, &custResource))
	{
		HPAK_GetDataPointer("custom.hpk", &custResource, &pbuf, &size);
#ifdef REHLDS_FIXES
		if (pbuf && size)
		{
			Netchan_CreateFileFragmentsFromBuffer(TRUE, &host_client->netchan, name, pbuf, size);
			Netchan_FragSend(&host_client->netchan);
		}
		// Mem_Free pbuf even if size is zero
		if (pbuf)
		{
			Mem_Free((void *)pbuf);
		}
#else // REHLDS_FIXES
		if (pbuf && size)
		{
			Netchan_CreateFileFragmentsFromBuffer(TRUE, &host_client->netchan, name, pbuf, size);
			Netchan_FragSend(&host_client->netchan);
			Mem_Free((void *)pbuf);
		}
#endif // REHLDS_FIXES
	}

#ifdef REHLDS_FIXES
	// TODO: Shouldn't we SV_FailDownload if hpak do not contain resource? Ok, let's do it
	if (pbuf == NULL || size == 0)
	{
		SV_FailDownload(name);
	}
#endif // REHLDS_FIXES
}

void SV_SetMaxclients(void)
{
	int i;
	client_t *cl;

	for (i = 0, cl = g_psvs.clients; i < g_psvs.maxclientslimit; i++, cl++)
		SV_ClearFrames(&cl->frames);

	g_psvs.maxclients = 1;
	i = COM_CheckParm("-maxplayers");

	if (i)
		g_psvs.maxclients = Q_atoi(com_argv[i + 1]);
	else
	{
		if (g_bIsDedicatedServer)
			g_psvs.maxclients = 6;
	}

	g_pcls.state = (cactive_t)(g_bIsDedicatedServer == FALSE);

	if (g_psvs.maxclients > 32)
		g_psvs.maxclients = 32;
	if (g_psvs.maxclients < 1)
		g_psvs.maxclients = 6;

	if (g_bIsDedicatedServer)
		g_psvs.maxclientslimit = 32;
	else if(host_parms.memsize > 0x1000000)
		g_psvs.maxclientslimit = 4;

	SV_UPDATE_BACKUP = 8;
	SV_UPDATE_MASK = 7;

	if(g_psvs.maxclients != 1)
	{
		SV_UPDATE_BACKUP = 64;
		SV_UPDATE_MASK = 63;
	}

	g_psvs.clients = (client_t *)Hunk_AllocName(sizeof(client_t) * g_psvs.maxclientslimit, "clients");
	for (i = 0, cl = g_psvs.clients; i < g_psvs.maxclientslimit; i++, cl++)
	{
		Q_memset(cl, 0, sizeof(client_t));

		cl->resourcesneeded.pPrev = &cl->resourcesneeded;
		cl->resourcesneeded.pNext = &cl->resourcesneeded;
		cl->resourcesonhand.pPrev = &cl->resourcesonhand;
		cl->resourcesonhand.pNext = &cl->resourcesonhand;
	}
	if (g_psvs.maxclients >= 2)
		Cvar_SetValue("deathmatch", 1.0);
	else Cvar_SetValue("deathmatch", 0.0);
	SV_AllocClientFrames();

	if (g_psvs.maxclientslimit < g_psvs.maxclients)
		g_psvs.maxclients = g_psvs.maxclientslimit;

	Rehlds_Interfaces_InitClients();
}

void SV_HandleRconPacket(void)
{
	MSG_BeginReading();
	MSG_ReadLong();
	char* s = MSG_ReadStringLine();
	Cmd_TokenizeString(s);
	const char* c = Cmd_Argv(0);
	if (!Q_strcmp(c, "getchallenge"))
	{
		SVC_GetChallenge();
	}
	else if (!Q_stricmp(c, "challenge"))
	{
		SVC_ServiceChallenge();
	}
	else if (!Q_strcmp(c, "rcon"))
	{
		SV_Rcon(&net_from);
	}
}

void SV_CheckCmdTimes(void)
{
	static double lastreset;

	if (Host_IsSinglePlayerGame())
		return;

	if (realtime - lastreset < 1.0)
		return;

	lastreset = realtime;
	for (int i = g_psvs.maxclients - 1; i >= 0; i--)
	{
		client_t* cl = &g_psvs.clients[i];
		if (!cl->connected || !cl->active)
			continue;

		if (cl->connecttime == 0.0)
			cl->connecttime = realtime;

		float dif = cl->connecttime + cl->cmdtime - realtime;
		if (dif > clockwindow.value)
		{
			// KTP: SV_RunCmd will now discard this client's movement for up to
			// clockwindow (0.5s) — the rubber-band case the net: record counts.
			// Re-fires each second the drift persists (this loop is 1 Hz), so
			// the field is penalty-seconds, not distinct incidents.
			if (g_ktp_profiling_enabled && !cl->fakeclient)
				KTP_NetSampleIgnoreCmd(i, cl->proxy);
			cl->ignorecmdtime = clockwindow.value + realtime;
			cl->cmdtime = realtime - cl->connecttime;
		}

		if (dif < -clockwindow.value)
			cl->cmdtime = realtime - cl->connecttime;
	}
}

void SV_CheckForRcon(void)
{
	if (g_psv.active || g_pcls.state != ca_dedicated || giActive == DLL_CLOSE || !host_initialized)
		return;

	while (NET_GetPacket(NS_SERVER))
	{
		if (SV_FilterPacket())
		{
			SV_SendBan();
		}
		else
		{
			if (*(uint32 *)net_message.data == 0xFFFFFFFF)
				SV_HandleRconPacket();
		}
	}
}

qboolean SV_IsSimulating(void)
{
	if (g_psv.paused)
		return FALSE;

	if (g_psvs.maxclients > 1)
		return TRUE;

	if (!key_dest && (g_pcls.state == ca_active || g_pcls.state == ca_dedicated))
		return TRUE;

	return FALSE;
}

void SV_CheckMapDifferences(void)
{
	static double lastcheck;

	if (realtime - lastcheck < 5.0)
		return;

	lastcheck = realtime;
	for (int i = 0; i < g_psvs.maxclients; i++)
	{
		client_t *cl = &g_psvs.clients[i];
		if (!cl->active || !cl->crcValue)
			continue;

		if (cl->netchan.remote_address.type == NA_LOOPBACK)
			continue;

		if (cl->crcValue != g_psv.worldmapCRC)
			cl->netchan.message.flags |= SIZEBUF_OVERFLOWED;
	}
}

// KTP Modification: Allow HUD updates during pause
void EXT_FUNC SV_UpdatePausedHUD_Internal(void)
{
	// Default implementation: Hook chain allows plugins to update HUD
	// AMX plugins (via REAPI) will hook this to send HUD messages during pause
}

void SV_UpdatePausedHUD(void)
{
	// KTP Modification: Don't check g_psv.paused here because it may be temporarily set to 0
	// for chat processing. The caller (SV_Frame_Internal) only calls this when !shouldSimulate,
	// so we know we're truly paused even if g_psv.paused is temporarily 0.

	// Call hook chain to allow plugins to update HUD during pause
	g_RehldsHookchains.m_SV_UpdatePausedHUD.callChain(SV_UpdatePausedHUD_Internal);
}

// KTP: one reset list, two callers -- the interval summary and the disabled->enabled
// transition. They were separate lists and had already drifted apart.
void KTP_ProfileResetInterval(void)
{
	g_ktp_profile_acc_readpackets = 0.0;
	g_ktp_profile_acc_physics = 0.0;
	g_ktp_profile_acc_misc1 = 0.0;
	g_ktp_profile_acc_sendmessages = 0.0;
	g_ktp_profile_acc_post = 0.0;
	g_ktp_profile_acc_steam = 0.0;
	g_ktp_profile_acc_full = 0.0;
	g_ktp_profile_acc_interframe = 0.0;
	g_ktp_profile_acc_interframe_count = 0;
	g_ktp_profile_acc_frames = 0;
	g_ktp_profile_acc_edicts_max = 0;
	g_ktp_profile_peak_readpackets = 0.0;
	g_ktp_profile_peak_physics = 0.0;
	g_ktp_profile_peak_misc1 = 0.0;
	g_ktp_profile_peak_sendmessages = 0.0;
	g_ktp_profile_peak_post = 0.0;
	g_ktp_profile_peak_steam = 0.0;
	g_ktp_profile_peak_full = 0.0;
	g_ktp_profile_peak_interframe = 0.0;
	g_ktp_send_worst_time_peak = 0.0;
	g_ktp_send_worst_slot_peak = -1;
	g_ktp_send_count_peak = 0;
	g_ktp_phys_startframe_peak = 0.0;
	g_ktp_phys_entloop_peak = 0.0;
	g_ktp_logio_worst = 0.0;
	g_ktp_conio_worst_us.store(0, std::memory_order_relaxed);
	g_ktp_logaddr_io_worst = 0.0;
	g_ktp_file_io_worst = 0.0;
	g_ktp_fileq_worst_us.store(0, std::memory_order_relaxed);  // logq_drops is lifetime, not reset
	g_ktp_net_ignorecmd_hits = 0;
	g_ktp_net_drops = 0;
	g_ktp_net_latzero = 0;
	g_ktp_net_updates = 0;
	Q_memset(g_ktp_net_send_gap_hist, 0, sizeof(g_ktp_net_send_gap_hist));
	g_ktp_net_send_gaps = 0;
	g_ktp_net_choke_peak = 0;
	g_ktp_net_loss_peak = 0.0f;
	g_ktp_net_latency_peak = 0.0f;
	g_ktp_net_latency_peak_slot = -1;
	g_ktp_net_seen_mask = 0;
	g_ktp_net_lagcomp_mask = 0;
	g_ktp_net_maxunlag_hits = 0;
	g_ktp_net_maxunlag_excess_peak = 0.0f;
	g_ktp_net_maxunlag_excess_slot = -1;
	g_ktp_net_shadow_hits = 0;
	g_ktp_net_shadow_peak = 0.0f;
	g_ktp_net_shadow_peak_slot = -1;
	g_ktp_rewind_attempts = 0;
	g_ktp_rewind_miss = 0;
	g_ktp_rewind_skip = 0;
	g_ktp_rewind_depth_peak = 0.0f;
	g_ktp_rewind_depth_slot = -1;
	g_ktp_rewind_dist_peak_sq = 0.0f;
	g_ktp_rewind_dist_slot = -1;
	g_ktp_net_loss_peak_slot = -1;
	g_ktp_net_subinterval = 0;
	g_ktp_net_connecting_mask = 0;
	g_ktp_net_established_mask = 0;
	g_ktp_net_synth_ms = 0;
	g_ktp_net_interp_cap_hits = 0;
	g_ktp_net_interp_floor_hits = 0;
	g_ktp_net_interp_diff_peak = 0.0f;
	g_ktp_net_interp_diff_slot = -1;
	g_ktp_push_rotate = 0;
	g_ktp_push_move = 0;
	g_ktp_push_episodes = 0;
	g_ktp_push_untracked = 0;
	g_ktp_push_blocked_time = 0.0;
	g_ktp_push_guard = 0;
	g_ktp_push_guard_skip = 0;
	g_ktp_push_track_n = 0;
	g_ktp_contain_stops = 0;
	g_ktp_contain_tests = 0;
	g_ktp_contain_hits = 0;
	g_ktp_contain_unblocked = 0;
	g_ktp_contain_blind = 0;
	g_ktp_contain_last_ent = -1;
	g_ktp_contain_episodes = 0;
	g_ktp_contain_untracked = 0;
	g_ktp_contain_track_n = 0;
	// ping_stamp survives on purpose: it tracks connection identity, not the interval.
	// g_ktp_net_session survives too: it is the connection, emitted at disconnect.
	for (int i = 0; i < MAX_CLIENTS; i++)
	{
		g_ktp_net_ping_min[i] = 9999.0f;
		g_ktp_net_ping_max[i] = -9999.0f;
		g_ktp_net_drops_slot[i] = 0;
		g_ktp_net_latzero_slot[i] = 0;
		g_ktp_net_updates_slot[i] = 0;
		g_ktp_rewind_miss_slot[i] = 0;
		g_ktp_net_subinterval_slot[i] = 0;
		g_ktp_net_synth_ms_slot[i] = 0;
		g_ktp_push_victim_slot[i] = 0;
		g_ktp_contain_slot[i] = 0;
	}
}

void SV_Frame()
{
	g_RehldsHookchains.m_SV_Frame.callChain(SV_Frame_Internal);
}

void EXT_FUNC SV_Frame_Internal()
{
	if (!g_psv.active)
		return;

	// KTP: Frame profiling - capture start time if enabled
	double ktp_t_frame_start = 0.0, ktp_t_readpackets = 0.0, ktp_t_physics = 0.0;
	double ktp_t_misc1 = 0.0, ktp_t_sendmessages = 0.0, ktp_t_post = 0.0, ktp_t_steam = 0.0;
	double ktp_t_full_start = 0.0;
	double ktp_t_interframe = 0.0;
	qboolean ktp_profiling = (ktp_profile_frame.value != 0.0f);
	g_ktp_profiling_enabled = (ktp_profiling != 0);  // Set global for sub-functions

	// KTP: Re-enabling after a disabled stretch used to carry the old lifecycle
	// state forward -- prev_frame_end from minutes ago produced a nonsense first
	// interframe reading, and a stale last_log_time made the first summary cover
	// an interval that never happened.
	{
		static qboolean s_ktp_profiling_was = 0;
		if (ktp_profiling && !s_ktp_profiling_was)
		{
			KTP_ProfileResetInterval();
			g_ktp_profile_prev_frame_end = 0.0;   // suppresses the first interframe sample
			g_ktp_profile_last_log_time = realtime;
		}
		s_ktp_profiling_was = ktp_profiling;
	}

	if (ktp_profiling)
	{
		ktp_t_full_start = Sys_FloatTime();
		ktp_t_frame_start = ktp_t_full_start;

		// Measure inter-frame gap (time since previous SV_Frame_Internal ended)
		if (g_ktp_profile_prev_frame_end > 0.0)
		{
			ktp_t_interframe = ktp_t_full_start - g_ktp_profile_prev_frame_end;
		}

		// Reset per-frame I/O accumulators (written by Log_Printf/Con_Printf)
		g_ktp_logio_frame = 0.0;
		g_ktp_conio_frame_us.store(0, std::memory_order_relaxed);
		g_ktp_logaddr_io_frame = 0.0;
		g_ktp_file_io_frame = 0.0;

#ifndef _WIN32
		// Snapshot page-fault counters so a spike frame can report its delta
		g_ktp_ru_frame_start_valid = false;
		if (ktp_profile_spike_threshold.value > 0.0f)
		{
			struct rusage ktp_ru;
			if (getrusage(RUSAGE_SELF, &ktp_ru) == 0)
			{
				g_ktp_ru_minflt_frame_start = ktp_ru.ru_minflt;
				g_ktp_ru_majflt_frame_start = ktp_ru.ru_majflt;
				g_ktp_ru_frame_start_valid = true;
			}
		}
#endif
	}


	gGlobalVariables.frametime = host_frametime;
	g_psv.oldtime = g_psv.time;
	SV_CheckCmdTimes();
	SV_ReadPackets();

	// KTP: Profile - capture time after ReadPackets
	if (ktp_profiling)
	{
		double now = Sys_FloatTime();
		ktp_t_readpackets = now - ktp_t_frame_start;
		ktp_t_frame_start = now;
	}

	// ORDERING CRITICAL: Capture simulation state BEFORE clearing g_psv.paused below.
	// SV_IsSimulating() reads g_psv.paused — if called after the clear, physics would
	// run on every paused frame. Do not reorder this block.
	qboolean shouldSimulate = SV_IsSimulating();

	// Track whether we're doing a temporary unpause
	// When plugin calls SetServerPause(), it will clear this flag
	// This lets us distinguish between temporary (for chat) and permanent (plugin) unpause
	int wasPaused = g_psv.paused;
	g_ktp_temporary_unpause = 0;  // Reset flag

	// Store the restore decision NOW to prevent race condition
	// If we check g_ktp_temporary_unpause later, a plugin could change it mid-frame
	int shouldRestorePause = 0;

	if (wasPaused) {
		g_psv.paused = 0;  // Temporarily unpause for entire frame
		g_ktp_temporary_unpause = 1;  // Mark that this is temporary
		shouldRestorePause = 1;  // Capture restore decision before frame processing
	}

	// KTP: Reset paused-branch sub-phase globals every frame so [KTP_SPIKE_PHYS]
	// on an unpaused-frame spike doesn't inherit stale paused-frame values.
	// The SV_Physics sub-phase globals (startframe/entloop) are intentionally
	// NOT reset here — they remain whatever the last simulating frame captured,
	// so a paused-frame spike can still see context from prior unpaused work.
	if (ktp_profiling)
	{
		g_ktp_phys_paused_startframe = 0.0;
		g_ktp_phys_paused_hud = 0.0;
	}

	if (shouldSimulate)
	{
		SV_Physics();
		g_psv.time += host_frametime;
	}
	else
	{
		// When paused, SV_Physics() doesn't run, so:
		// - No player movement, weapon firing, damage, or game simulation
		// - Game time (g_psv.time) doesn't advance
		// - Player physics frozen (frametime = 0)
		//
		// The g_psv.paused flag was cleared above to allow chat processing
		double ktp_paused_t0 = 0.0;
		if (ktp_profiling) ktp_paused_t0 = Sys_FloatTime();

		gEntityInterface.pfnStartFrame();

		if (ktp_profiling)
		{
			double ktp_paused_t1 = Sys_FloatTime();
			g_ktp_phys_paused_startframe = ktp_paused_t1 - ktp_paused_t0;
			ktp_paused_t0 = ktp_paused_t1;
		}

		SV_UpdatePausedHUD();

		if (ktp_profiling)
			g_ktp_phys_paused_hud = Sys_FloatTime() - ktp_paused_t0;
	}

	// KTP: Profile - capture time after Physics
	if (ktp_profiling)
	{
		double now = Sys_FloatTime();
		ktp_t_physics = now - ktp_t_frame_start;
		ktp_t_frame_start = now;
	}

	SV_RequestMissingResourcesFromClients();
	SV_CheckTimeouts();
	SV_KtpFlushSuppressedRconAudits();

	// KTP: Profile - capture time after misc1 (RequestMissing + CheckTimeouts)
	if (ktp_profiling)
	{
		double now = Sys_FloatTime();
		ktp_t_misc1 = now - ktp_t_frame_start;
		ktp_t_frame_start = now;
	}

	SV_SendClientMessages();

	// KTP: Profile - capture time after SendClientMessages
	if (ktp_profiling)
	{
		double now = Sys_FloatTime();
		ktp_t_sendmessages = now - ktp_t_frame_start;
		ktp_t_frame_start = now;
	}

	// KTP Modification: Restore pause state AFTER message sending
	// Only restore if the temporary unpause flag is still set, meaning the plugin
	// did NOT explicitly change the pause state during this frame.
	// If a plugin called SetServerPause(), it clears g_ktp_temporary_unpause,
	// signaling that the pause state change was intentional and should persist.
	if (shouldRestorePause && g_ktp_temporary_unpause) {
		// Restore the pause state that was active at frame start
		g_psv.paused = wasPaused;
	}
	g_ktp_temporary_unpause = 0;  // Always clear the temporary flag at frame end

	SV_CheckMapDifferences();
	SV_GatherStatistics();

	// KTP: Profile - capture time after post (pause restore + CheckMapDiff + GatherStats)
	if (ktp_profiling)
	{
		double now = Sys_FloatTime();
		ktp_t_post = now - ktp_t_frame_start;
		ktp_t_frame_start = now;
	}

	Steam_RunFrame();

	// KTP: Profile - capture time after Steam_RunFrame + accumulate stats
	if (ktp_profiling)
	{
		double ktp_t_frame_end = Sys_FloatTime();
		ktp_t_steam = ktp_t_frame_end - ktp_t_frame_start;
		double full_frame_time = ktp_t_frame_end - ktp_t_full_start;
		double sum_phases = ktp_t_readpackets + ktp_t_physics + ktp_t_misc1 + ktp_t_sendmessages + ktp_t_post + ktp_t_steam;
		double gap = full_frame_time - sum_phases;

		// Record frame end time for inter-frame gap measurement
		g_ktp_profile_prev_frame_end = ktp_t_frame_end;

		// Accumulate for averaging
		g_ktp_profile_acc_readpackets += ktp_t_readpackets;
		g_ktp_profile_acc_physics += ktp_t_physics;
		g_ktp_profile_acc_misc1 += ktp_t_misc1;
		g_ktp_profile_acc_sendmessages += ktp_t_sendmessages;
		g_ktp_profile_acc_post += ktp_t_post;
		g_ktp_profile_acc_steam += ktp_t_steam;
		g_ktp_profile_acc_full += full_frame_time;

		// Accumulate inter-frame gap
		if (ktp_t_interframe > 0.0)
		{
			g_ktp_profile_acc_interframe += ktp_t_interframe;
			g_ktp_profile_acc_interframe_count++;
			if (ktp_t_interframe > g_ktp_profile_peak_interframe)
				g_ktp_profile_peak_interframe = ktp_t_interframe;

			// Alert on large inter-frame gaps (rate-limited to 1/sec, separate from spike alerts)
			if (ktp_t_interframe * 1000.0 > 3.0)
			{
				double current_gap_time = ktp_t_full_start;  // reuse already-captured timestamp
				if (current_gap_time - g_ktp_profile_last_gap_spike_time >= 1.0)
				{
					g_ktp_profile_last_gap_spike_time = current_gap_time;
					Log_Printf("[KTP_GAP] interframe=%.3fms (time between SV_Frame_Internal calls)\n",
						ktp_t_interframe * 1000.0);
				}
			}
		}
		g_ktp_profile_acc_frames++;

		// Track peak entity count
		if (g_psv.num_edicts > g_ktp_profile_acc_edicts_max)
			g_ktp_profile_acc_edicts_max = g_psv.num_edicts;

		// Track peak times for worst-case analysis
		if (ktp_t_readpackets > g_ktp_profile_peak_readpackets)
			g_ktp_profile_peak_readpackets = ktp_t_readpackets;
		if (ktp_t_physics > g_ktp_profile_peak_physics)
			g_ktp_profile_peak_physics = ktp_t_physics;
		if (ktp_t_misc1 > g_ktp_profile_peak_misc1)
			g_ktp_profile_peak_misc1 = ktp_t_misc1;
		if (ktp_t_sendmessages > g_ktp_profile_peak_sendmessages)
			g_ktp_profile_peak_sendmessages = ktp_t_sendmessages;
		if (ktp_t_post > g_ktp_profile_peak_post)
			g_ktp_profile_peak_post = ktp_t_post;
		if (ktp_t_steam > g_ktp_profile_peak_steam)
			g_ktp_profile_peak_steam = ktp_t_steam;
		if (full_frame_time > g_ktp_profile_peak_full)
			g_ktp_profile_peak_full = full_frame_time;

		// KTP: Spike alert - log individual frame breakdown when threshold exceeded
		double spike_threshold_ms = ktp_profile_spike_threshold.value;
		if (spike_threshold_ms > 0.0 && full_frame_time * 1000.0 > spike_threshold_ms)
		{
			double current_spike_time = ktp_t_frame_end;  // reuse already-captured timestamp
			// Rate limit: at most 1 spike log per second
			if (current_spike_time - g_ktp_profile_last_spike_time >= 1.0)
			{
				g_ktp_profile_last_spike_time = current_spike_time;
				// KTP: Capture frame I/O + fault counters before this block's own
				// Log_Printf calls add to them.
				double spike_logio = g_ktp_logio_frame;
				double spike_conio = g_ktp_conio_frame_us.load(std::memory_order_relaxed) / 1000000.0;
				double spike_logaddr = g_ktp_logaddr_io_frame;
				double spike_file = g_ktp_file_io_frame;
				long spike_minflt = 0, spike_majflt = 0;
#ifndef _WIN32
				struct rusage ktp_spike_ru;
				if (g_ktp_ru_frame_start_valid && getrusage(RUSAGE_SELF, &ktp_spike_ru) == 0)
				{
					spike_minflt = ktp_spike_ru.ru_minflt - g_ktp_ru_minflt_frame_start;
					spike_majflt = ktp_spike_ru.ru_majflt - g_ktp_ru_majflt_frame_start;
				}
#endif
				Log_Printf("[KTP_SPIKE] full=%.3fms read=%.3fms phys=%.3fms misc1=%.3fms send=%.3fms post=%.3fms steam=%.3fms gap=%.3fms\n",
					full_frame_time * 1000.0,
					ktp_t_readpackets * 1000.0,
					ktp_t_physics * 1000.0,
					ktp_t_misc1 * 1000.0,
					ktp_t_sendmessages * 1000.0,
					ktp_t_post * 1000.0,
					ktp_t_steam * 1000.0,
					gap * 1000.0);
				// KTP: Gate each detail line on its phase owning a share of the
				// frame — emitted unconditionally, every spike produced every
				// line and the aggregator's per-phase counters were all the same
				// number. The umbrella line above still carries every phase.
				// Out-of-range shares are documented at the declaration; do not clamp here.
				double spike_phase_floor = full_frame_time * ktp_profile_spike_phase_share.value;
				// Not a sum: logaddr and file are timed INSIDE the logio span
				// (sv_log.cpp), and Log_Printf's echo puts most of conio there too,
				// so adding them double-counts. Worst single sink is the honest one.
				double spike_io_worst = (spike_logio > spike_conio) ? spike_logio : spike_conio;

				if (ktp_t_readpackets >= spike_phase_floor)
				{
					Log_Printf("[KTP_SPIKE_READ] pkts=%d(cl=%d,conn=%d,frag=%d) recv=%.3fms proc=%.3fms worst=%.3fms\n",
						g_ktp_read_pkt_count,
						g_ktp_read_pkt_client,
						g_ktp_read_pkt_connectionless,
						g_ktp_read_pkt_fragment,
						g_ktp_read_time_recv * 1000.0,
						g_ktp_read_time_process * 1000.0,
						g_ktp_read_worst_pkt * 1000.0);
				}
				// KTP: Emit spike-frame phys sub-phases. Unlike [KTP_PROFILE]
				// phys_detail_peak (interval peak), this captures the values
				// produced by *this* spike frame — so a phys-dominant spike
				// shows exactly which sub-phase absorbed the time.
				// startframe/entloop are populated when SV_Physics ran this frame;
				// paused_startframe/paused_hud are populated when the paused else-
				// branch ran. On any given spike at least one pair will be zero.
				if (ktp_t_physics >= spike_phase_floor)
				{
					Log_Printf("[KTP_SPIKE_PHYS] startframe=%.3fms entloop=%.3fms paused_startframe=%.3fms paused_hud=%.3fms\n",
						g_ktp_phys_startframe * 1000.0,
						g_ktp_phys_entloop * 1000.0,
						g_ktp_phys_paused_startframe * 1000.0,
						g_ktp_phys_paused_hud * 1000.0);
				}
				// KTP: Spike I/O attribution — log/console time spent this frame,
				// split by sink (logaddr = logaddress UDP sendto, file = qconsole.log
				// disk), plus the frame's page-fault delta. The entloop attribution
				// (CP-master think, closed-source DoD) was retired post-audit; the
				// [KTP_SPIKE_PHYS] entloop= field still flags a phys-dominant spike.
				// Gated on its own worst sink rather than a named phase: I/O time is
				// spread across the umbrella phases, so there is no single one to
				// measure it against. faults= is carried on NO other line, and a
				// major-fault stall costs no I/O time — so it must open this gate
				// itself or it is suppressed exactly when it matters.
				// Also emit when nothing else did: faults= lives on no other line, and a
				// gap/misc1-dominated spike with a fault burst would otherwise carry no
				// detail at all. Guarantees every spike has at least one attributing line.
				bool ktp_any_detail = (ktp_t_readpackets >= spike_phase_floor)
					|| (ktp_t_physics >= spike_phase_floor)
					|| (ktp_t_sendmessages >= spike_phase_floor)
					|| (ktp_t_steam >= spike_phase_floor);
				if (spike_io_worst >= spike_phase_floor || spike_majflt > 0 || !ktp_any_detail)
				{
					Log_Printf("[KTP_SPIKE_IO] logio=%.3fms logaddr=%.3fms file=%.3fms conio=%.3fms faults=%ld/%ld\n",
						spike_logio * 1000.0,
						spike_logaddr * 1000.0,
						spike_file * 1000.0,
						spike_conio * 1000.0,
						spike_minflt, spike_majflt);
				}
				// KTP: Spike-frame send attribution. These per-client values were already
				// collected but only surfaced on the interval [KTP_PROFILE] send_detail
				// line, so a send-dominant spike could not be attributed to a client.
				if (ktp_t_sendmessages >= spike_phase_floor)
				{
					Log_Printf("[KTP_SPIKE_SEND] send=%.3fms clients=%d worst_slot=%d worst=%.3fms\n",
						ktp_t_sendmessages * 1000.0,
						g_ktp_send_client_count,
						g_ktp_send_worst_client_slot,
						g_ktp_send_worst_client_time * 1000.0);
				}
				// KTP: No sub-phase instrumentation -- ktp_t_steam is one span around the
				// Steam block, so this carries the aggregate only. It exists because the
				// aggregator counts the line and the column was otherwise structurally zero.
				// Add sub-phases here if a steam-dominant spike needs a culprit.
				if (ktp_t_steam >= spike_phase_floor)
				{
					Log_Printf("[KTP_SPIKE_STEAM] steam=%.3fms\n",
						ktp_t_steam * 1000.0);
				}
			}
		}

		// Check if it's time to log summary
		double current_time = realtime;
		if (g_ktp_profile_last_log_time == 0.0)
			g_ktp_profile_last_log_time = current_time;

		double interval = ktp_profile_interval.value;
		if (interval < 1.0) interval = 1.0;  // Minimum 1 second

		if (current_time - g_ktp_profile_last_log_time >= interval && g_ktp_profile_acc_frames > 0)
		{
			double elapsed = current_time - g_ktp_profile_last_log_time;
			int frames = g_ktp_profile_acc_frames;

			// Calculate averages (in milliseconds)
			double avg_read = (g_ktp_profile_acc_readpackets / frames) * 1000.0;
			double avg_phys = (g_ktp_profile_acc_physics / frames) * 1000.0;
			double avg_misc1 = (g_ktp_profile_acc_misc1 / frames) * 1000.0;
			double avg_send = (g_ktp_profile_acc_sendmessages / frames) * 1000.0;
			double avg_post = (g_ktp_profile_acc_post / frames) * 1000.0;
			double avg_steam = (g_ktp_profile_acc_steam / frames) * 1000.0;
			double avg_full = (g_ktp_profile_acc_full / frames) * 1000.0;
			double avg_fps = frames / elapsed;
			double avg_gap = avg_full - (avg_read + avg_phys + avg_misc1 + avg_send + avg_post + avg_steam);

			// Peaks in milliseconds
			double peak_read = g_ktp_profile_peak_readpackets * 1000.0;
			double peak_phys = g_ktp_profile_peak_physics * 1000.0;
			double peak_misc1 = g_ktp_profile_peak_misc1 * 1000.0;
			double peak_send = g_ktp_profile_peak_sendmessages * 1000.0;
			double peak_post = g_ktp_profile_peak_post * 1000.0;
			double peak_steam = g_ktp_profile_peak_steam * 1000.0;
			double peak_full = g_ktp_profile_peak_full * 1000.0;

			// Log to server log file
			Log_Printf("[KTP_PROFILE] frames=%d fps=%.1f edicts_max=%d\n",
				frames, avg_fps, g_ktp_profile_acc_edicts_max);
			Log_Printf("[KTP_PROFILE] avg: read=%.3fms phys=%.3fms misc1=%.3fms send=%.3fms post=%.3fms steam=%.3fms full=%.3fms\n",
				avg_read, avg_phys, avg_misc1, avg_send, avg_post, avg_steam, avg_full);
			Log_Printf("[KTP_PROFILE] peak: read=%.3fms phys=%.3fms misc1=%.3fms send=%.3fms post=%.3fms steam=%.3fms full=%.3fms\n",
				peak_read, peak_phys, peak_misc1, peak_send, peak_post, peak_steam, peak_full);
			Log_Printf("[KTP_PROFILE] gap=%.3fms (full - sum of phases)\n",
				avg_gap);

			// Physics sub-phase interval peaks (from SV_Physics). The old
			// phys_detail line printed the last frame's instantaneous values —
			// it read baseline forever and never showed a spike.
			Log_Printf("[KTP_PROFILE] phys_detail_peak: startframe=%.3fms entloop=%.3fms\n",
				g_ktp_phys_startframe_peak * 1000.0, g_ktp_phys_entloop_peak * 1000.0);
			// Worst single log/console write this interval. logaddr_worst vs
			// file_worst splits the logio sink: UDP sendto to a logaddress
			// (HLStatsX backpressure) vs the server L-log write (disk, or just
			// the ring enqueue with the async writer on). qconsole.log is a
			// different sink and is conprintf_worst, not this one.
			Log_Printf("[KTP_PROFILE] io: logprintf_worst=%.3fms conprintf_worst=%.3fms logaddr_worst=%.3fms file_worst=%.3fms fileq_worst=%.3fms logq_drops=%u ctl_drops=%u writer_alive=%d condbg_drops=%u\n",
				g_ktp_logio_worst * 1000.0, g_ktp_conio_worst_us.load(std::memory_order_relaxed) / 1000.0,
				g_ktp_logaddr_io_worst * 1000.0, g_ktp_file_io_worst * 1000.0,
				g_ktp_fileq_worst_us.load(std::memory_order_relaxed) / 1000.0,
				g_ktp_logq_drops.load(std::memory_order_relaxed),
				g_ktp_logq_ctl_drops.load(std::memory_order_relaxed),
				KTP_Log_WriterAlive() ? 1 : 0,
				g_ktp_condbg_drops.load(std::memory_order_relaxed));
			uint32 ktp_cb_drops = KTP_Steam_CallbackDrops();
			if (ktp_cb_drops)
				Log_Printf("[KTP_STEAM_CB_DROPS] lifetime=%u -- auth/policy callbacks were discarded\n", ktp_cb_drops);
			// Per-client send detail — interval peak, not the boundary frame.
			// The slot indexes a persistent array, so a client who left mid-interval
			// leaves a stale name rather than an invalid read.
			if (g_ktp_send_worst_slot_peak >= 0) {
				client_t *worst_cl = &g_psvs.clients[g_ktp_send_worst_slot_peak];
				Log_Printf("[KTP_PROFILE] send_detail_peak: worst_client=%d(%s) time=%.3fms clients_sent=%d\n",
					g_ktp_send_worst_slot_peak, worst_cl->name,
					g_ktp_send_worst_time_peak * 1000.0, g_ktp_send_count_peak);
			}

			// Inter-frame gap stats
			double avg_interframe = (g_ktp_profile_acc_interframe_count > 0) ?
				(g_ktp_profile_acc_interframe / g_ktp_profile_acc_interframe_count) * 1000.0 : 0.0;
			double peak_interframe = g_ktp_profile_peak_interframe * 1000.0;
			Log_Printf("[KTP_PROFILE] interframe: avg=%.3fms peak=%.3fms\n",
				avg_interframe, peak_interframe);

			// Net-health record: did packets arrive, and in what state is the
			// client — the half of the shot pipeline the CPU records cannot see.
			// Aggregates are running peaks/counters from the packet sites; this
			// scan is once per interval over maxclients.
			if (ktp_profile_net.value != 0.0f)
			{
				int net_clients = 0;
				int net_lagcomp_off = 0;
				int net_lagcomp_slot = -1;
				float net_jitter_worst = 0.0f;
				int net_jitter_slot = -1;
				// Interval masks, not a boundary scan: a client who toggled
				// cl_lc off or left before the boundary still shows up.
				for (int i = 0; i < MAX_CLIENTS; i++)
				{
					if (!(g_ktp_net_seen_mask & (1u << i)))
						continue;
					net_clients++;
					if (g_ktp_net_lagcomp_mask & (1u << i))
					{
						net_lagcomp_off++;
						if (net_lagcomp_slot < 0)
							net_lagcomp_slot = i;
					}
					if (g_ktp_net_ping_max[i] >= g_ktp_net_ping_min[i])
					{
						float spread = g_ktp_net_ping_max[i] - g_ktp_net_ping_min[i];
						if (spread > net_jitter_worst)
						{
							net_jitter_worst = spread;
							net_jitter_slot = i;
						}
					}
				}
				// unlag= is the global kill state: lagcomp_off=0 under sv_unlag 0
				// would otherwise read as "compensation is working" when it is
				// off for everyone.
				// maxunlag= is the ceiling the excess is measured against: the
				// same excess means something different at 0.3 than at 0.5, and
				// the cvar is settable live.
				// updates= is a server total across every slot that received
				// one; the per-client rate that answers cl_updaterate is
				// updates_worst_n on net_detail:, divided by the interval.
				// lat_pop=/jit_pop= say how many clients a latency figure
				// describes; every _worst field names only one of them.
				// send_gap_p95/p99 are the gap between datagrams to one client,
				// pooled over clients, in us (10 us bins). Appended last: the
				// aggregator's parsers are not end-anchored.
				int net_lat_pop[KTP_NET_LAT_POP_N];
				int net_jit_pop[KTP_NET_JIT_POP_N];
				int net_connecting = KTP_NetPopulation(net_lat_pop, net_jit_pop);
				Log_Printf("[KTP_PROFILE] net: clients=%d unlag=%d lagcomp_off=%d ignorecmd_hits=%u drops=%u latzero=%u choke_peak=%d loss_worst=%.0f latency_worst=%.1fms jitter_worst=%.1fms maxunlag=%.0fms maxunlag_hits=%u maxunlag_excess_worst=%.1fms shadow=%.0fms shadow_hits=%u shadow_worst=%.1fms updates=%u subinterval=%u connecting=%d synth_ms=%u interp_cap_hits=%u interp_floor_hits=%u interp_diff_worst=%.1fms lat_pop=%d/%d/%d/%d/%d/%d/%d jit_pop=%d/%d/%d/%d/%d send_gap_p95=%uus send_gap_p99=%uus\n",
					net_clients, sv_unlag.value != 0.0f ? 1 : 0, net_lagcomp_off,
					g_ktp_net_ignorecmd_hits, g_ktp_net_drops, g_ktp_net_latzero,
					g_ktp_net_choke_peak, g_ktp_net_loss_peak,
					g_ktp_net_latency_peak * 1000.0,
					net_jitter_worst * 1000.0,
					sv_maxunlag.value * 1000.0,
					g_ktp_net_maxunlag_hits,
					g_ktp_net_maxunlag_excess_peak * 1000.0,
					sv_maxunlag_shadow.value * 1000.0,
					g_ktp_net_shadow_hits,
					g_ktp_net_shadow_peak * 1000.0,
					g_ktp_net_updates,
					g_ktp_net_subinterval,
					net_connecting,
					g_ktp_net_synth_ms,
					g_ktp_net_interp_cap_hits,
					g_ktp_net_interp_floor_hits,
					g_ktp_net_interp_diff_peak * 1000.0,
					net_lat_pop[0], net_lat_pop[1], net_lat_pop[2], net_lat_pop[3],
					net_lat_pop[4], net_lat_pop[5], net_lat_pop[6],
					net_jit_pop[0], net_jit_pop[1], net_jit_pop[2], net_jit_pop[3], net_jit_pop[4],
					KTP_NetSendGapPercentileUs(95), KTP_NetSendGapPercentileUs(99));
				// Slot→name detail so the aggregates are actionable without a
				// status query. Slots index a persistent array, so a client who
				// left mid-interval leaves a stale name — same caveat as
				// send_detail_peak.
				uint32 net_drops_worst_n = 0;
				uint32 net_latzero_worst_n = 0;
				int net_drops_slot = KTP_NetWorstSlot(g_ktp_net_drops_slot, &net_drops_worst_n);
				int net_latzero_slot = KTP_NetWorstSlot(g_ktp_net_latzero_slot, &net_latzero_worst_n);
				// The busiest slot is the one whose count answers the update-rate
				// question: it is one client's own total, uncontaminated by how
				// many others were connected.
				uint32 net_updates_worst_n = 0;
				int net_updates_slot = KTP_NetWorstSlot(g_ktp_net_updates_slot, &net_updates_worst_n);
				uint32 net_subinterval_worst_n = 0;
				int net_subinterval_slot = KTP_NetWorstSlot(g_ktp_net_subinterval_slot, &net_subinterval_worst_n);
				uint32 net_synth_worst_n = 0;
				int net_synth_slot = KTP_NetWorstSlot(g_ktp_net_synth_ms_slot, &net_synth_worst_n);
				if (net_lagcomp_slot >= 0 || net_jitter_slot >= 0 || g_ktp_net_latency_peak_slot >= 0
					|| g_ktp_net_maxunlag_excess_slot >= 0 || g_ktp_net_shadow_peak_slot >= 0
					|| net_drops_slot >= 0 || net_latzero_slot >= 0 || net_updates_slot >= 0
					|| g_ktp_net_loss_peak_slot >= 0 || net_subinterval_slot >= 0
					|| net_synth_slot >= 0 || g_ktp_net_interp_diff_slot >= 0)
				{
					Log_Printf("[KTP_PROFILE] net_detail: lagcomp_first=%d(%s) latency_worst=%d(%s) jitter_worst=%d(%s) maxunlag_excess_worst=%d(%s) shadow_worst=%d(%s) drops_worst=%d(%s) drops_worst_n=%u latzero_worst=%d(%s) latzero_worst_n=%u updates_worst=%d(%s) updates_worst_n=%u loss_worst=%d(%s) loss_worst_n=%.0f subinterval_worst=%d(%s) subinterval_worst_n=%u synth_worst=%d(%s) synth_worst_n=%u interp_diff_worst=%d(%s)\n",
						net_lagcomp_slot,
						net_lagcomp_slot >= 0 ? g_psvs.clients[net_lagcomp_slot].name : "-",
						g_ktp_net_latency_peak_slot,
						g_ktp_net_latency_peak_slot >= 0 ? g_psvs.clients[g_ktp_net_latency_peak_slot].name : "-",
						net_jitter_slot,
						net_jitter_slot >= 0 ? g_psvs.clients[net_jitter_slot].name : "-",
						g_ktp_net_maxunlag_excess_slot,
						g_ktp_net_maxunlag_excess_slot >= 0 ? g_psvs.clients[g_ktp_net_maxunlag_excess_slot].name : "-",
						g_ktp_net_shadow_peak_slot,
						g_ktp_net_shadow_peak_slot >= 0 ? g_psvs.clients[g_ktp_net_shadow_peak_slot].name : "-",
						net_drops_slot,
						net_drops_slot >= 0 ? g_psvs.clients[net_drops_slot].name : "-",
						net_drops_worst_n,
						net_latzero_slot,
						net_latzero_slot >= 0 ? g_psvs.clients[net_latzero_slot].name : "-",
						net_latzero_worst_n,
						net_updates_slot,
						net_updates_slot >= 0 ? g_psvs.clients[net_updates_slot].name : "-",
						net_updates_worst_n,
						g_ktp_net_loss_peak_slot,
						g_ktp_net_loss_peak_slot >= 0 ? g_psvs.clients[g_ktp_net_loss_peak_slot].name : "-",
						g_ktp_net_loss_peak,
						net_subinterval_slot,
						net_subinterval_slot >= 0 ? g_psvs.clients[net_subinterval_slot].name : "-",
						net_subinterval_worst_n,
						net_synth_slot,
						net_synth_slot >= 0 ? g_psvs.clients[net_synth_slot].name : "-",
						net_synth_worst_n,
						g_ktp_net_interp_diff_slot,
						g_ktp_net_interp_diff_slot >= 0 ? g_psvs.clients[g_ktp_net_interp_diff_slot].name : "-");
				}

				// Every field above describes the network a shot rode; these
				// describe whether the rewind judging it ran at all. A miss
				// rewinds nothing — the whole packet is judged at present time.
				Log_Printf("[KTP_PROFILE] rewind: attempts=%u miss=%u skip=%u depth_worst=%.1fms dist_worst=%.1fu\n",
					g_ktp_rewind_attempts, g_ktp_rewind_miss, g_ktp_rewind_skip,
					g_ktp_rewind_depth_peak * 1000.0,
					sqrt(g_ktp_rewind_dist_peak_sq));

				uint32 rewind_miss_worst_n = 0;
				int rewind_miss_slot = KTP_NetWorstSlot(g_ktp_rewind_miss_slot, &rewind_miss_worst_n);
				if (rewind_miss_slot >= 0 || g_ktp_rewind_depth_slot >= 0 || g_ktp_rewind_dist_slot >= 0)
				{
					// Slots name the SHOOTER — the client whose SV_SetupMove pass
					// this was — not the target that got moved.
					Log_Printf("[KTP_PROFILE] rewind_detail: miss_worst=%d(%s) miss_worst_n=%u depth_worst=%d(%s) dist_worst=%d(%s)\n",
						rewind_miss_slot,
						rewind_miss_slot >= 0 ? g_psvs.clients[rewind_miss_slot].name : "-",
						rewind_miss_worst_n,
						g_ktp_rewind_depth_slot,
						g_ktp_rewind_depth_slot >= 0 ? g_psvs.clients[g_ktp_rewind_depth_slot].name : "-",
						g_ktp_rewind_dist_slot,
						g_ktp_rewind_dist_slot >= 0 ? g_psvs.clients[g_ktp_rewind_dist_slot].name : "-");
				}
			}

			// Pushers that failed to move because something was in the way.
			// Emitted every interval so a zero reads as measured, not absent.
			{
				uint32 push_client_blocks = 0;
				int push_victims = 0;
				for (int i = 0; i < MAX_CLIENTS; i++)
				{
					if (g_ktp_push_victim_slot[i])
					{
						push_client_blocks += g_ktp_push_victim_slot[i];
						push_victims++;
					}
				}
				uint32 push_blocked = g_ktp_push_rotate + g_ktp_push_move;
				Log_Printf("[KTP_PROFILE] push: blocked=%u rotate=%u move=%u episodes=%u pushers=%d untracked=%u client_blocks=%u victims=%d blocked_ms=%.1f guard=%u guard_skip=%u\n",
					push_blocked, g_ktp_push_rotate, g_ktp_push_move, g_ktp_push_episodes,
					g_ktp_push_track_n, g_ktp_push_untracked, push_client_blocks, push_victims,
					g_ktp_push_blocked_time * 1000.0, g_ktp_push_guard, g_ktp_push_guard_skip);

				int push_worst = KTP_PushWorstTrack();
				uint32 push_victim_worst_n = 0;
				int push_victim_worst = KTP_NetWorstSlot(g_ktp_push_victim_slot, &push_victim_worst_n);
				if (push_worst >= 0 || push_victim_worst >= 0)
				{
					// Names are read now, not at the block: an entry from before a
					// changelevel names nothing on this map, so it prints as '-'.
					const char *push_class = "-";
					const char *push_target = "-";
					int push_ent = -1;
					uint32 push_worst_n = 0;
					uint32 push_worst_episodes = 0;
					if (push_worst >= 0)
					{
						const ktp_push_track_t *t = &g_ktp_push_track[push_worst];
						push_ent = t->pusher;
						push_worst_n = t->blocks;
						push_worst_episodes = t->episodes;
						if (t->spawn == g_psvs.spawncount && t->pusher > 0 && t->pusher < g_psv.num_edicts
							&& !g_psv.edicts[t->pusher].free)
						{
							const edict_t *pe = &g_psv.edicts[t->pusher];
							if (pe->v.classname)
								push_class = &pr_strings[pe->v.classname];
							if (pe->v.targetname && pr_strings[pe->v.targetname])
								push_target = &pr_strings[pe->v.targetname];
						}
					}
					// Victim names share send_detail_peak's stale-name caveat.
					Log_Printf("[KTP_PROFILE] push_detail: pusher_worst=%d(%s/%s) pusher_worst_n=%u pusher_worst_episodes=%u victim_worst=%d(%s) victim_worst_n=%u\n",
						push_ent, push_class, push_target, push_worst_n, push_worst_episodes,
						push_victim_worst,
						push_victim_worst >= 0 ? g_psvs.clients[push_victim_worst].name : "-",
						push_victim_worst_n);
				}
			}

			// A client hull inside a pusher that already stopped. Unlike a block this
			// is not a failure the engine reported, so armed= and stops= carry whether
			// the probe ran at all: without them a quiet line reads as a clean fleet.
			{
				int contain_clients = 0;
				for (int i = 0; i < MAX_CLIENTS; i++)
				{
					if (g_ktp_contain_slot[i])
						contain_clients++;
				}
				// episodes= is the figure to read: hits= counts one per arrival, so a
				// player standing in a door inflates it with nothing new happening.
				Log_Printf("[KTP_PROFILE] contain: armed=%d stops=%u tests=%u hits=%u episodes=%u unblocked=%u blind=%u clients=%d pushers=%d untracked=%u\n",
					ktp_pusher_contain_report.value != 0.0f ? 1 : 0,
					g_ktp_contain_stops, g_ktp_contain_tests, g_ktp_contain_hits,
					g_ktp_contain_episodes, g_ktp_contain_unblocked, g_ktp_contain_blind,
					contain_clients, g_ktp_contain_track_n, g_ktp_contain_untracked);

				if (g_ktp_contain_hits)
				{
					uint32 contain_worst_n = 0;
					int contain_worst = KTP_NetWorstSlot(g_ktp_contain_slot, &contain_worst_n);

					// Names share push_detail's stale-name caveat: an entry from before a
					// changelevel names nothing on this map and prints as '-'.
					const char *contain_class = "-";
					const char *contain_target = "-";
					if (g_ktp_contain_last_spawn == g_psvs.spawncount && g_ktp_contain_last_ent > 0
						&& g_ktp_contain_last_ent < g_psv.num_edicts && !g_psv.edicts[g_ktp_contain_last_ent].free)
					{
						const edict_t *ce = &g_psv.edicts[g_ktp_contain_last_ent];
						if (ce->v.classname)
							contain_class = &pr_strings[ce->v.classname];
						if (ce->v.targetname && pr_strings[ce->v.targetname])
							contain_target = &pr_strings[ce->v.targetname];
					}
					Log_Printf("[KTP_PROFILE] contain_detail: pusher_last=%d(%s/%s) victim_worst=%d(%s) victim_worst_n=%u\n",
						g_ktp_contain_last_ent, contain_class, contain_target,
						contain_worst,
						contain_worst >= 0 ? g_psvs.clients[contain_worst].name : "-",
						contain_worst_n);
				}

				// One record per contained door, naming the map and targetname captured
				// when it happened -- the only form that still identifies the door after
				// a changelevel. Bounded by the track table, and silent when nothing hit.
				for (int i = 0; i < g_ktp_contain_track_n; i++)
				{
					const ktp_contain_track_t *ct = &g_ktp_contain_track[i];
					if (!ct->episodes)
						continue;

					Log_Printf("[KTP_PROFILE] contain_episode: pusher=%d(%s/%s) map=%s episodes=%u hits=%u arrivals=%d\n",
						ct->pusher,
						ct->classname[0] ? ct->classname : "-",
						ct->target[0] ? ct->target : "-",
						ct->map[0] ? ct->map : "-",
						ct->episodes, ct->hits, ct->stops);
				}
			}

			// Reset accumulators
			KTP_ProfileResetInterval();
			g_ktp_profile_last_log_time = current_time;
		}
	}
}

void SV_Drop_f(void)
{
	if (cmd_source == src_command)
	{
		Cmd_ForwardToServer();
	}
	else
	{
		SV_EndRedirect();
		SV_BroadcastPrintf("%s dropped\n", host_client->name);
		SV_DropClient(host_client, FALSE, "Client sent 'drop'");
	}
}

void SV_RegisterDelta(char *name, char *loadfile)
{
	delta_t *pdesc = NULL;
	if (!DELTA_Load(name, &pdesc, loadfile))
		Sys_Error("%s: Error parsing %s!!!\n", __func__, loadfile);

	delta_info_t *p = (delta_info_t *)Mem_ZeroMalloc(sizeof(delta_info_t));
	p->loadfile = Mem_Strdup(loadfile);
	p->name = Mem_Strdup(name);
	p->delta = pdesc;
	p->next = g_sv_delta;
	g_sv_delta = p;

#if (defined(REHLDS_OPT_PEDANTIC) || defined(REHLDS_FIXES)) && defined REHLDS_JIT
	g_DeltaJitRegistry.CreateAndRegisterDeltaJIT(pdesc);
#endif
}

void SV_InitDeltas(void)
{
	Con_DPrintf("Initializing deltas\n");
	SV_RegisterDelta("clientdata_t", "delta.lst");
	SV_RegisterDelta("entity_state_t", "delta.lst");
	SV_RegisterDelta("entity_state_player_t", "delta.lst");
	SV_RegisterDelta("custom_entity_state_t", "delta.lst");
	SV_RegisterDelta("usercmd_t", "delta.lst");
	SV_RegisterDelta("weapon_data_t", "delta.lst");
	SV_RegisterDelta("event_t", "delta.lst");

	g_pplayerdelta = SV_LookupDelta("entity_state_player_t");
	if (!g_pplayerdelta)
		Sys_Error("%s: No entity_state_player_t encoder on server!\n", __func__);

	g_pentitydelta = SV_LookupDelta("entity_state_t");
	if (!g_pentitydelta)
		Sys_Error("%s: No entity_state_t encoder on server!\n", __func__);

	g_pcustomentitydelta = SV_LookupDelta("custom_entity_state_t");
	if (!g_pcustomentitydelta)
		Sys_Error("%s: No custom_entity_state_t encoder on server!\n", __func__);

	g_pclientdelta = SV_LookupDelta("clientdata_t");
	if (!g_pclientdelta)
		Sys_Error("%s: No clientdata_t encoder on server!\n", __func__);

	g_pweapondelta = SV_LookupDelta("weapon_data_t");
	if (!g_pweapondelta)
		Sys_Error("%s: No weapon_data_t encoder on server!\n", __func__);

	g_peventdelta = SV_LookupDelta("event_t");
	if (!g_peventdelta)
		Sys_Error("%s: No event_t encoder on server!\n", __func__);

#ifdef REHLDS_OPT_PEDANTIC
	g_pusercmddelta = SV_LookupDelta("usercmd_t");
	if (!g_pusercmddelta)
		Sys_Error("%s: No usercmd_t encoder on server!\n", __func__);
#endif

#if (defined(REHLDS_OPT_PEDANTIC) || defined(REHLDS_FIXES)) && defined REHLDS_JIT
	g_DeltaJitRegistry.CreateAndRegisterDeltaJIT(&g_MetaDelta[0]);
#endif
}

void SV_InitEncoders(void)
{
	delta_t *pdesc;
	delta_info_t *p;
	for (p = g_sv_delta; p != NULL; p = p->next)
	{
		pdesc = p->delta;
		if (Q_strlen(pdesc->conditionalencodename) > 0)
			pdesc->conditionalencode = DELTA_LookupEncoder(pdesc->conditionalencodename);
	}
}

void SV_Init(void)
{
	Cmd_AddCommand("banid", SV_BanId_f);
	Cmd_AddCommand("removeid", SV_RemoveId_f);
	Cmd_AddCommand("listid", SV_ListId_f);
	Cmd_AddCommand("writeid", SV_WriteId_f);
	Cmd_AddCommand("resetrcon", SV_ResetRcon_f);
#ifdef REHLDS_FIXES
	Cmd_AddCommand("rcon_adduser", SV_RconAddUser_f);
	Cmd_AddCommand("rcon_deluser", SV_RconDelUser_f);
	Cmd_AddCommand("rcon_users", SV_RconUsers_f);
#endif
	Cmd_AddCommand("logaddress", SV_SetLogAddress_f);
	Cmd_AddCommand("logaddress_add", SV_AddLogAddress_f);
	Cmd_AddCommand("logaddress_del", SV_DelLogAddress_f);
	Cmd_AddCommand("log", SV_ServerLog_f);
	Cmd_AddCommand("serverinfo", SV_Serverinfo_f);
	Cmd_AddCommand("localinfo", SV_Localinfo_f);
	Cmd_AddCommand("showinfo", SV_ShowServerinfo_f);
	Cmd_AddCommand("user", SV_User_f);
	Cmd_AddCommand("users", SV_Users_f);
	Cmd_AddCommand("dlfile", SV_BeginFileDownload_f);
	Cmd_AddCommand("addip", SV_AddIP_f);
	Cmd_AddCommand("removeip", SV_RemoveIP_f);
	Cmd_AddCommand("listip", SV_ListIP_f);
	Cmd_AddCommand("writeip", SV_WriteIP_f);
	Cmd_AddCommand("dropclient", SV_Drop_f);
	Cmd_AddCommand("spawn", SV_Spawn_f);
	Cmd_AddCommand("new", SV_New_f);
	Cmd_AddCommand("sendres", SV_SendRes_f);
	Cmd_AddCommand("sendents", SV_SendEnts_f);
	Cmd_AddCommand("fullupdate", SV_FullUpdate_f);

	Cvar_RegisterVariable(&sv_failuretime);
	Cvar_RegisterVariable(&sv_voiceenable);
	Cvar_RegisterVariable(&rcon_password);
	Cvar_RegisterVariable(&sv_enableoldqueries);
	Cvar_RegisterVariable(&mp_consistency);
	Cvar_RegisterVariable(&sv_instancedbaseline);
	Cvar_RegisterVariable(&sv_contact);
	Cvar_RegisterVariable(&sv_unlag);
	Cvar_RegisterVariable(&sv_maxunlag);
	Cvar_RegisterVariable(&sv_maxunlag_shadow);
	Cvar_RegisterVariable(&sv_unlagpush);
	Cvar_RegisterVariable(&sv_unlagsamples);
	Cvar_RegisterVariable(&sv_unlag_estimator);
	Cvar_RegisterVariable(&sv_unlag_percmd);
	Cvar_RegisterVariable(&sv_filterban);
	Cvar_RegisterVariable(&sv_maxupdaterate);
	Cvar_RegisterVariable(&sv_minupdaterate);
	Cvar_RegisterVariable(&sv_logrelay);
	Cvar_RegisterVariable(&sv_lan);
	Cvar_DirectSet(&sv_lan, PF_IsDedicatedServer() ? "0" : "1");
	Cvar_RegisterVariable(&sv_lan_rate);
	Cvar_RegisterVariable(&sv_proxies);
	Cvar_RegisterVariable(&sv_outofdatetime);
	Cvar_RegisterVariable(&sv_visiblemaxplayers);
	Cvar_RegisterVariable(&sv_password);
	Cvar_RegisterVariable(&sv_aim);
#ifdef REHLDS_FIXES
	Cvar_RegisterVariable(&sv_allow_autoaim);
#endif
	Cvar_RegisterVariable(&violence_hblood);
	Cvar_RegisterVariable(&violence_ablood);
	Cvar_RegisterVariable(&violence_hgibs);
	Cvar_RegisterVariable(&violence_agibs);
	Cvar_RegisterVariable(&sv_newunit);
	Cvar_RegisterVariable(&sv_gravity);
	Cvar_RegisterVariable(&sv_friction);
	Cvar_RegisterVariable(&sv_edgefriction);
	Cvar_RegisterVariable(&sv_stopspeed);
	Cvar_RegisterVariable(&sv_maxspeed);
	Cvar_RegisterVariable(&sv_footsteps);
	Cvar_RegisterVariable(&sv_accelerate);
	Cvar_RegisterVariable(&sv_stepsize);
	Cvar_RegisterVariable(&sv_bounce);
	Cvar_RegisterVariable(&sv_airaccelerate);
	Cvar_RegisterVariable(&sv_wateraccelerate);
	Cvar_RegisterVariable(&sv_waterfriction);
	Cvar_RegisterVariable(&sv_skycolor_r);
	Cvar_RegisterVariable(&sv_skycolor_g);
	Cvar_RegisterVariable(&sv_skycolor_b);
	Cvar_RegisterVariable(&sv_skyvec_x);
	Cvar_RegisterVariable(&sv_skyvec_y);
	Cvar_RegisterVariable(&sv_skyvec_z);
	Cvar_RegisterVariable(&sv_timeout);
	Cvar_RegisterVariable(&sv_clienttrace);
	Cvar_RegisterVariable(&sv_zmax);
	Cvar_RegisterVariable(&sv_wateramp);
	Cvar_RegisterVariable(&sv_skyname);
	Cvar_RegisterVariable(&sv_maxvelocity);
	Cvar_RegisterVariable(&ktp_pusher_clock_quantize);
	Cvar_RegisterVariable(&ktp_pusher_contain_report);
	Cvar_RegisterVariable(&ktp_pusher_step_hz);
	Cvar_RegisterVariable(&ktp_door_reversal_guard);
	Cvar_RegisterVariable(&sv_cheats);
	Cvar_HookVariable(sv_cheats.name, &sv_cheats_hook);
	if (COM_CheckParm("-dev"))
		Cvar_SetValue("sv_cheats", 1.0);
	Cvar_RegisterVariable(&sv_spectatormaxspeed);
	Cvar_RegisterVariable(&sv_allow_download);
	Cvar_RegisterVariable(&sv_allow_upload);
	Cvar_RegisterVariable(&sv_max_upload);
	Cvar_RegisterVariable(&sv_send_logos);
	Cvar_RegisterVariable(&sv_send_resources);
	Cvar_RegisterVariable(&sv_logbans);
	Cvar_RegisterVariable(&hpk_maxsize);
	Cvar_RegisterVariable(&mapcyclefile);
	Cvar_HookVariable(mapcyclefile.name, &mapcyclefile_hook);
	Cvar_RegisterVariable(&motdfile);
	Cvar_RegisterVariable(&servercfgfile);
	Cvar_RegisterVariable(&mapchangecfgfile);
	Cvar_RegisterVariable(&lservercfgfile);
	Cvar_RegisterVariable(&logsdir);
	Cvar_RegisterVariable(&bannedcfgfile);
#ifdef REHLDS_FIXES
	Cvar_RegisterVariable(&listipcfgfile);
	Cvar_RegisterVariable(&syserror_logfile);
#endif
	Cvar_RegisterVariable(&sv_rcon_minfailures);
	Cvar_RegisterVariable(&sv_rcon_maxfailures);
	Cvar_RegisterVariable(&sv_rcon_minfailuretime);
	Cvar_RegisterVariable(&sv_rcon_banpenalty);
	Cvar_RegisterVariable(&sv_minrate);
	Cvar_RegisterVariable(&sv_maxrate);
	Cvar_RegisterVariable(&max_queries_sec);
	Cvar_RegisterVariable(&max_queries_sec_global);
	Cvar_RegisterVariable(&max_queries_window);
	Cvar_RegisterVariable(&sv_logblocks);
	Cvar_RegisterVariable(&sv_downloadurl);
	Cvar_RegisterVariable(&sv_version);
	Cvar_RegisterVariable(&sv_allow_dlfile);
#ifdef REHLDS_FIXES
	Cvar_RegisterVariable(&sv_tags);
	Cvar_RegisterVariable(&sv_force_ent_intersection);
	Cvar_RegisterVariable(&sv_echo_unknown_cmd);
	Cvar_RegisterVariable(&sv_auto_precache_sounds_in_models);
	Cvar_RegisterVariable(&sv_delayed_spray_upload);
	Cvar_RegisterVariable(&sv_rehlds_force_dlmax);
	Cvar_RegisterVariable(&sv_rehlds_hull_centering);
	Cvar_RegisterVariable(&sv_rcon_condebug);
	Cvar_RegisterVariable(&sv_rehlds_userinfo_transmitted_fields);
	Cvar_RegisterVariable(&sv_rehlds_attachedentities_playeranimationspeed_fix);
	Cvar_RegisterVariable(&sv_rehlds_local_gametime);
	Cvar_RegisterVariable(&sv_rehlds_send_mapcycle);
	Cvar_RegisterVariable(&sv_rehlds_maxclients_from_single_ip);

	Cvar_RegisterVariable(&sv_rollspeed);
	Cvar_RegisterVariable(&sv_rollangle);
	Cvar_RegisterVariable(&sv_use_entity_file);
	Cvar_RegisterVariable(&sv_usercmd_custom_random_seed);
	Cvar_RegisterVariable(&sv_rehlds_allow_large_sprays);
#endif

	// KTP: Hostname broadcast control (AMXX sets to 1 when safe to broadcast)
	Cvar_RegisterVariable(&ktp_hostname_broadcast);

	// KTP: Silent pause control (no "PAUSED" overlay on clients)
	Cvar_RegisterVariable(&ktp_silent_pause);

	// KTP: Extension-load sentinel (deploy scripts assert >= 1 via rcon)
	Cvar_RegisterVariable(&ktp_extension_loaded);

	// KTP: Frame profiling system
	Cvar_RegisterVariable(&ktp_profile_frame);
	Cvar_RegisterVariable(&ktp_profile_interval);
	Cvar_RegisterVariable(&ktp_profile_net);
	Cmd_AddCommand("ktp_net_flush", KTP_NetFlush_f);
	Cmd_AddCommand("ktp_net_label", KTP_NetLabel_f);
	Cvar_RegisterVariable(&ktp_profile_spike_threshold);
	Cvar_RegisterVariable(&ktp_profile_steam_detail);
	Cvar_RegisterVariable(&ktp_profile_spike_phase_share);

	// KTP: Async log-file writer (mode latches at Log_Open, i.e. next map)
	Cvar_RegisterVariable(&ktp_log_async);

	// KTP: headnode visibility from per-node masks (same answer as the walk)
	Cvar_RegisterVariable(&ktp_headnode_mask);

	// KTP: route ClientUserInfoChanged through the hookchain (extension-mode
	// client_infochanged + CPlayer::name refresh). Read live per userinfo update,
	// so `ktp_userinfo_hook 0` takes effect immediately — no map change, no swap.
	Cvar_RegisterVariable(&ktp_userinfo_hook);

	//------------------------------------------------
	// Movevars cvarhook registers
	//------------------------------------------------
	CVARHOOK_MOVEVARS(sv_gravity);
	CVARHOOK_MOVEVARS(sv_stopspeed);
	CVARHOOK_MOVEVARS(sv_maxspeed);
	CVARHOOK_MOVEVARS(sv_spectatormaxspeed);
	CVARHOOK_MOVEVARS(sv_accelerate);
	CVARHOOK_MOVEVARS(sv_airaccelerate);
	CVARHOOK_MOVEVARS(sv_wateraccelerate);
	CVARHOOK_MOVEVARS(sv_friction);
	CVARHOOK_MOVEVARS(sv_edgefriction);
	CVARHOOK_MOVEVARS(sv_waterfriction);
	CVARHOOK_MOVEVARS(sv_bounce);
	CVARHOOK_MOVEVARS(sv_stepsize);
	CVARHOOK_MOVEVARS(sv_maxvelocity);
	CVARHOOK_MOVEVARS(sv_zmax);
	CVARHOOK_MOVEVARS(sv_wateramp);
	CVARHOOK_MOVEVARS(sv_footsteps);
	CVARHOOK_MOVEVARS(sv_rollangle);
	CVARHOOK_MOVEVARS(sv_rollspeed);
	CVARHOOK_MOVEVARS(sv_skycolor_r);
	CVARHOOK_MOVEVARS(sv_skycolor_g);
	CVARHOOK_MOVEVARS(sv_skycolor_b);
	CVARHOOK_MOVEVARS(sv_skyvec_x);
	CVARHOOK_MOVEVARS(sv_skyvec_y);
	CVARHOOK_MOVEVARS(sv_skyvec_z);
	CVARHOOK_MOVEVARS(sv_skyname);

	for (int i = 0; i < MAX_MODELS; i++)
	{
		Q_snprintf(localmodels[i], sizeof(localmodels[i]), "*%i", i);
	}

	g_psvs.isSecure = FALSE;

	for (int i = 0; i < g_psvs.maxclientslimit; i++)
	{
		client_t *cl = &g_psvs.clients[i];
		SV_ClearFrames(&cl->frames);
		Q_memset(cl, 0, sizeof(client_t));
		cl->resourcesonhand.pPrev = &cl->resourcesonhand;
		cl->resourcesonhand.pNext = &cl->resourcesonhand;
		cl->resourcesneeded.pPrev = &cl->resourcesneeded;
		cl->resourcesneeded.pNext = &cl->resourcesneeded;
	}

	PM_Init(&g_svmove);
	SV_AllocClientFrames();
	SV_InitDeltas();
	SV_ChallengesInit();
}

void SV_Shutdown(void)
{
#if (defined(REHLDS_OPT_PEDANTIC) || defined(REHLDS_FIXES)) && defined REHLDS_JIT
	g_DeltaJitRegistry.Cleanup();
#endif
	delta_info_t *p = g_sv_delta;
	while (p)
	{
		delta_info_t *n = p->next;
		if (p->delta)
			DELTA_FreeDescription(&p->delta);

		Mem_Free(p->name);
		Mem_Free(p->loadfile);
		Mem_Free(p);
		p = n;
	}

	g_sv_delta = NULL;
}

qboolean SV_CompareUserID(USERID_t *id1, USERID_t *id2)
{
	return g_RehldsHookchains.m_SV_CompareUserID.callChain(SV_CompareUserID_internal, id1, id2);
}

qboolean EXT_FUNC SV_CompareUserID_internal(USERID_t *id1, USERID_t *id2)
{
	if (id1 == NULL || id2 == NULL)
		return FALSE;

	if (id1->idtype != id2->idtype)
		return FALSE;

	if (id1->idtype != AUTH_IDTYPE_STEAM && id1->idtype != AUTH_IDTYPE_VALVE)
		return FALSE;

	char szID1[64];
	char szID2[64];

	Q_strncpy(szID1, SV_GetIDString(id1), sizeof(szID1) - 1);
	szID1[sizeof(szID1) - 1] = 0;

	Q_strncpy(szID2, SV_GetIDString(id2), sizeof(szID2) - 1);
	szID2[sizeof(szID2) - 1] = 0;

	return Q_stricmp(szID1, szID2) ? FALSE : TRUE;
}

char* SV_GetIDString(USERID_t *id)
{
	return g_RehldsHookchains.m_SV_GetIDString.callChain(SV_GetIDString_internal, id);
}

char* EXT_FUNC SV_GetIDString_internal(USERID_t *id)
{
	static char idstr[64];

	idstr[0] = 0;

	if (!id)
	{
		return idstr;
	}

	switch (id->idtype)
	{
	case AUTH_IDTYPE_STEAM:
		if (sv_lan.value != 0.0f)
		{
			Q_strncpy(idstr, "STEAM_ID_LAN", ARRAYSIZE(idstr) - 1);
		}
		else if (!id->m_SteamID)
		{
			Q_strncpy(idstr, "STEAM_ID_PENDING", ARRAYSIZE(idstr) - 1);
		}
		else
		{
			TSteamGlobalUserID steam2ID = Steam_Steam3IDtoSteam2(id->m_SteamID);
			Q_snprintf(idstr, ARRAYSIZE(idstr) - 1, "STEAM_%u:%u:%u", steam2ID.m_SteamInstanceID, steam2ID.m_SteamLocalUserID.Split.High32bits, steam2ID.m_SteamLocalUserID.Split.Low32bits);
		}
		break;
	case AUTH_IDTYPE_VALVE:
		if (sv_lan.value != 0.0f)
		{
			Q_strncpy(idstr, "VALVE_ID_LAN", ARRAYSIZE(idstr) - 1);
		}
		else if (!id->m_SteamID)
		{
			Q_strncpy(idstr, "VALVE_ID_PENDING", ARRAYSIZE(idstr) - 1);
		}
		else
		{
			TSteamGlobalUserID steam2ID = Steam_Steam3IDtoSteam2(id->m_SteamID);
			Q_snprintf(idstr, ARRAYSIZE(idstr) - 1, "VALVE_%u:%u:%u", steam2ID.m_SteamInstanceID, steam2ID.m_SteamLocalUserID.Split.High32bits, steam2ID.m_SteamLocalUserID.Split.Low32bits);
		}
		break;
	case AUTH_IDTYPE_LOCAL:
		Q_strncpy(idstr, "HLTV", ARRAYSIZE(idstr) - 1);
		break;
	default:
		Q_strncpy(idstr, "UNKNOWN", ARRAYSIZE(idstr) - 1);
		break;
	}
	// Don't be paranoid
	//idstr[ARRAYSIZE(idstr) - 1] = 0;

	return idstr;
}

char *SV_GetClientIDString(client_t *client)
{
	static char idstr[64];

	idstr[0] = 0;

	if (!client)
	{
		return idstr;
	}

	if (client->netchan.remote_address.type == NA_LOOPBACK && client->network_userid.idtype == AUTH_IDTYPE_VALVE)
	{
		Q_snprintf(idstr, ARRAYSIZE(idstr) - 1, "VALVE_ID_LOOPBACK");
	}
	else
	{
		USERID_t *id = &client->network_userid;
		Q_snprintf(idstr, ARRAYSIZE(idstr) - 1, "%s", SV_GetIDString(id));
		idstr[ARRAYSIZE(idstr) - 1] = 0;
	}

	return idstr;
}

typedef struct GameToAppIDMapItem_s
{
	unsigned int iAppID;
	const char *pGameDir;
} GameToAppIDMapItem_t;

GameToAppIDMapItem_t g_GameToAppIDMap[11] = {
	{ 0x0A, "cstrike" },
	{ 0x14, "tfc" },
	{ 0x1E, "dod" },
	{ 0x28, "dmc" },
	{ 0x32, "gearbox" },
	{ 0x3C, "ricochet" },
	{ 0x46, "valve" },
	{ 0x50, "czero" },
	{ 0x64, "czeror" },
	{ 0x82, "bshift" },
	{ 0x96, "cstrike_beta" },
};

int GetGameAppID(void)
{
	char arg[260];
	char gd[260];

	COM_ParseDirectoryFromCmd("-game", gd, "valve");
	COM_FileBase(gd, arg);
	for (int i = 0; i < ARRAYSIZE(g_GameToAppIDMap); i++)
	{
		if (!Q_stricmp(g_GameToAppIDMap[i].pGameDir, arg))
			return g_GameToAppIDMap[i].iAppID;
	}

	return 70;
}

qboolean IsGameSubscribed(const char *gameName)
{
#ifdef _WIN32
	for (int i = 0; i < ARRAYSIZE(g_GameToAppIDMap); i++)
	{
		if (!Q_stricmp(g_GameToAppIDMap[i].pGameDir, gameName))
		{
			return ISteamApps_BIsSubscribedApp(g_GameToAppIDMap[i].iAppID);
		}
	}

	return ISteamApps_BIsSubscribedApp(70);
#else //_WIN32
	return 0;
#endif
}

NOXREF qboolean BIsValveGame(void)
{
	NOXREFCHECK;
	for (int i = 0; i < ARRAYSIZE(g_GameToAppIDMap); i++)
	{
		if (!Q_stricmp(g_GameToAppIDMap[i].pGameDir, com_gamedir))
			return TRUE;
	}
	return FALSE;
}
