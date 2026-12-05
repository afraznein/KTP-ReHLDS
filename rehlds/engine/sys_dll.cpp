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
#include <atomic>  // KTP: conio telemetry is cross-thread
#include "ktp_rewind.h"
#ifndef _WIN32
#include <pthread.h>
#endif

void(*Launcher_ConsolePrintf)(char *, ...);
char *(*Launcher_GetLocalizedString)(unsigned int);
int(*Launcher_MP3subsys_Suspend_Audio)(void);
void(*Launcher_MP3subsys_Resume_Audio)(void);
void(*VID_FlipScreen)(void);

//double curtime;
//double lastcurtime;
//qboolean sc_return_on_enter;

//char findbase[260];
//char findname[260];
//char findpath[260];
//char findpattern[260];

//const char g_szExtensionDllSubDir;
//const char g_szHalfLifeDllName;
//const char g_szBaseDllName;

char gszDisconnectReason[MAX_DISCONNECT_REASON];
char gszExtendedDisconnectReason[MAX_DISCONNECT_REASON];

qboolean gfExtendedError;
qboolean g_bIsDedicatedServer;

int giSubState;
int giActive;
int giStateInfo;
DLL_FUNCTIONS gEntityInterface;
NEW_DLL_FUNCTIONS gNewDLLFunctions;

extensiondll_t g_rgextdll[MAX_EXTENSION_DLL];

int g_iextdllMac;
modinfo_t gmodinfo;
qboolean gfBackground;
//int starttime;
//qboolean Win32AtLeastV4;
//int lowshift;
//double pfreq;
qboolean g_bPrintingKeepAliveDots;
//DWORD gProcessorSpeed;
#ifndef _WIN32
qboolean gHasMMXTechnology;
#endif // _WIN32
//volatile int sys_checksum;
//char *argv[MAX_NUM_ARGVS];
qboolean con_debuglog;

#ifdef REHLDS_FIXES
char g_szFindFirstFileName[MAX_PATH];
#endif

#ifdef _WIN32
int g_PerfCounterInitialized;
CRITICAL_SECTION g_PerfCounterMutex;

int g_PerfCounterShiftRightAmount;
double g_PerfCounterSlice;
double g_CurrentTime;
double g_StartTime;

int g_WinNTOrHigher;
#endif // _WIN32

int g_FPUCW_Mask_Prec_64Bit = 0;
int g_FPUCW_Mask_Prec_64Bit_2 = 0;
int g_FPUCW_Mask_Round_Trunc = 0;
int g_FPUCW_Mask_Round_Up = 0;

FileFindHandle_t g_hfind = FILESYSTEM_INVALID_FIND_HANDLE;

enginefuncs_t g_engfuncsExportedToDlls = {
	PF_precache_model_I, PF_precache_sound_I,
	PF_setmodel_I, PF_modelindex,
	ModelFrames, PF_setsize_I,
	PF_changelevel_I, PF_setspawnparms_I,
	SaveSpawnParms, PF_vectoyaw_I,
	PF_vectoangles_I, SV_MoveToOrigin_I,
	PF_changeyaw_I, PF_changepitch_I,
	FindEntityByString, GetEntityIllum,
	FindEntityInSphere, PF_checkclient_I,
	PVSFindEntities, PF_makevectors_I,
	AngleVectors_ext, PF_Spawn_I,
	PF_Remove_I, CreateNamedEntity,
	PF_makestatic_I, PF_checkbottom_I,
	PF_droptofloor_I, PF_walkmove_I,
	PF_setorigin_I, PF_sound_I,
	PF_ambientsound_I, PF_traceline_DLL,
	PF_TraceToss_DLL, TraceMonsterHull,
	TraceHull, TraceModel,
	TraceTexture, TraceSphere,
	PF_aim_I, PF_localcmd_I,
	PF_localexec_I, PF_stuffcmd_I,
	PF_particle_I, PF_lightstyle_I,
	PF_DecalIndex, PF_pointcontents_I,
	PF_MessageBegin_I, PF_MessageEnd_I,
	PF_WriteByte_I, PF_WriteChar_I,
	PF_WriteShort_I, PF_WriteLong_I,
	PF_WriteAngle_I, PF_WriteCoord_I,
	PF_WriteString_I, PF_WriteEntity_I,
	CVarRegister, CVarGetFloat,
	CVarGetString, CVarSetFloat,
	CVarSetString, AlertMessage,
	EngineFprintf, PvAllocEntPrivateData,
	PvEntPrivateData, FreeEntPrivateData,
	SzFromIndex, AllocEngineString,
	GetVarsOfEnt, PEntityOfEntOffset,
	EntOffsetOfPEntity, IndexOfEdict,
	PEntityOfEntIndex, FindEntityByVars,
	GetModelPtr, RegUserMsg,
	AnimationAutomove, GetBonePosition,
	FunctionFromName, NameForFunction,
	ClientPrintf, ServerPrint,
	Cmd_Args, Cmd_Argv, Cmd_Argc,
	GetAttachment, CRC32_Init,
	CRC32_ProcessBuffer, CRC32_ProcessByte,
	CRC32_Final, RandomLong,
	RandomFloat, PF_setview_I,
	PF_Time, PF_crosshairangle_I,
	COM_LoadFileForMe, COM_FreeFile,
	Host_EndSection, COM_CompareFileTime,
	COM_GetGameDir, Cvar_RegisterVariable,
	PF_FadeVolume, PF_SetClientMaxspeed,
	PF_CreateFakeClient_I,
	PF_RunPlayerMove_I,
	PF_NumberOfEntities_I,
	PF_GetInfoKeyBuffer_I, PF_InfoKeyValue_I,
	PF_SetKeyValue_I, PF_SetClientKeyValue_I,
	PF_IsMapValid_I, PF_StaticDecal,
	PF_precache_generic_I,
	PF_GetPlayerUserId, PF_BuildSoundMsg_I,
	PF_IsDedicatedServer, CVarGetPointer,
	PF_GetPlayerWONId, PF_RemoveKey_I,
	PF_GetPhysicsKeyValue,
	PF_SetPhysicsKeyValue,
	PF_GetPhysicsInfoString, EV_Precache,
	EV_Playback, SV_FatPVS, SV_FatPAS,
	SV_CheckVisibility, DELTA_SetField,
	DELTA_UnsetField, DELTA_AddEncoder,
	PF_GetCurrentPlayer, PF_CanSkipPlayer,
	DELTA_FindFieldIndex,
	DELTA_SetFieldByIndex,
	DELTA_UnsetFieldByIndex, PF_SetGroupMask,
	PF_CreateInstancedBaseline,
	PF_Cvar_DirectSet, PF_ForceUnmodified,
	PF_GetPlayerStats, Cmd_AddGameCommand,
	Voice_GetClientListening,
	Voice_SetClientListening,
	PF_GetPlayerAuthId, NULL,
	NULL, COM_FileSize,
	COM_GetApproxWavePlayLength,
	VGuiWrap2_IsInCareerMatch,
	VGuiWrap2_GetLocalizedStringLength,
	RegisterTutorMessageShown,
	GetTimesTutorMessageShown,
	ProcessTutorMessageDecayBuffer,
	ConstructTutorMessageDecayBuffer,
	ResetTutorMessageDecayData,
	QueryClientCvarValue, QueryClientCvarValue2,
	EngCheckParm
};

#ifdef _WIN32
void Sys_SetupFPUOptions()
{
#ifndef __SSE__
	static uint8 fpuOpts[32];

	__asm { fnstenv byte ptr fpuOpts }
	fpuOpts[0] |= 0x3Fu;
	__asm { fldenv  byte ptr fpuOpts }
#endif
}

void Sys_InitFPUControlWords()
{
#ifndef __SSE__
	int fpucw = 0;
	__asm { fnstcw fpucw }

	g_FPUCW_Mask_Prec_64Bit = (fpucw & 0xF0FF) | 0x300;
	g_FPUCW_Mask_Prec_64Bit_2 = (fpucw & 0xF0FF) | 0x300;
	g_FPUCW_Mask_Round_Trunc = (fpucw & 0xF0FF) | 0xC00;
	g_FPUCW_Mask_Round_Up = (fpucw & 0xF0FF) | 0x800;
#endif
}

void Sys_SetStartTime()
{
	int startTimeArg;

	Sys_FloatTime();
	startTimeArg = COM_CheckParm("-starttime");
	if (startTimeArg)
		g_CurrentTime = Q_atof(com_argv[startTimeArg + 1]);
	else
		g_CurrentTime = 0;

	g_StartTime = g_CurrentTime;
}

void __cdecl Sys_InitHardwareTimer()
{
	unsigned int perfHighPart;
	unsigned int perfLowPart;
	LARGE_INTEGER perfFreq;

	if (!g_PerfCounterInitialized)
	{
		InitializeCriticalSection(&g_PerfCounterMutex);
		g_PerfCounterInitialized = 1;
	}
	Sys_SetupFPUOptions();
	Sys_InitFPUControlWords();

	if (!CRehldsPlatformHolder::get()->QueryPerfFreq(&perfFreq))
		Sys_Error("%s: No hardware timer available", __func__);

	perfHighPart = perfFreq.HighPart;
	perfLowPart = perfFreq.LowPart;
	g_PerfCounterShiftRightAmount = 0;
	while (perfHighPart || perfLowPart > 2000000.0)
	{
		g_PerfCounterShiftRightAmount++;
		perfLowPart = (perfHighPart << 31) | (perfLowPart >> 1);
		perfHighPart >>= 1;
	}
	g_PerfCounterSlice = 1.0 / (double)perfLowPart;

	Sys_CheckOSVersion();
	Sys_SetStartTime();
}

int g_SavedFPUCW1 = 0;
void Sys_FPUCW_Push_Prec64() {
#ifndef __SSE__
	uint16 tmp = g_FPUCW_Mask_Prec_64Bit;
	__asm { fnstcw  g_SavedFPUCW1 }
	__asm { fldcw tmp }
#endif
}

void Sys_FPUCW_Pop_Prec64() {
#ifndef __SSE__
	uint16 tmp = g_SavedFPUCW1;
	__asm { fldcw tmp }
#endif
}

#endif // _WIN32

NOXREF void Sys_PageIn(void *ptr, int size)
{
	NOXREFCHECK;
}

// TODO: investigate filesystem_stdio problem (multiple enumeration of files).
const char *Sys_FindFirst(const char *path, char *basename)
{
	if (g_hfind != -1)
	{
		Sys_Error("%s: called without close", __func__);
	}

	const char *psz = FS_FindFirst(path, &g_hfind, 0);

#ifdef REHLDS_FIXES
	// Hack: store first file name to fix multiple enumeration of files in the filesystem module
	if (psz != NULL)
	{
		Q_strncpy(g_szFindFirstFileName, psz, MAX_PATH - 1);
	}
#endif // REHLDS_FIXES

	if (basename && psz)
	{
		COM_FileBase((char *)psz, basename);
	}

	return psz;
}

const char *Sys_FindFirstPathID(const char *path, char *pathid)
{
	//const char *psz;//unused?
	if (g_hfind != -1)
	{
		Sys_Error("%s: called without close", __func__);
	}

	return FS_FindFirst(path, &g_hfind, pathid);
}

// TODO: investigate filesystem_stdio problem (multiple enumeration of files).
const char *Sys_FindNext(char *basename)
{
	const char *psz = FS_FindNext(g_hfind);

#ifdef REHLDS_FIXES
	// Hack: stop if we are starting over again
	if (psz && !Q_strcmp(g_szFindFirstFileName, psz))
	{
		return NULL;
	}
#endif // REHLDS_FIXES

	if (basename && psz)
	{
		COM_FileBase((char *)psz, basename);
	}

	return psz;
}

void Sys_FindClose(void)
{
	if (g_hfind != -1)
	{
		FS_FindClose(g_hfind);
		g_hfind = -1;
	}

#ifdef REHLDS_FIXES
	g_szFindFirstFileName[0] = 0;
#endif // REHLDS_FIXES
}

NOBODY int glob_match_after_star(char *pattern, char *text);
//{
//	char *p;                                                     //   282
//	char *t;                                                     //   282
//	char c;                                                       //   283
//	char c1;                                                      //   283
//}

NOBODY int glob_match(char *pattern, char *text);
//{
//	char *p;                                                     //   325
//	char *t;                                                     //   325
//	char c;                                                       //   326
//
//match :                                                                //   386;
//	{
//		char c1;                                              //   347
//		int invert;                                           //   348
//		{
//			char cstart;                                  //   359
//			char cend;                                    //   359
//		}
//	}
//	glob_match_after_star(char *pattern,
//				char *text);   //   343
//}

NOXREF void Sys_MakeCodeWriteable(uint32 startaddr, uint32 length)
{
	NOXREFCHECK;
#ifdef _WIN32
	if (!VirtualProtect((LPVOID)startaddr, length, PAGE_EXECUTE_READWRITE, (PDWORD)&length))
		Sys_Error("%s: Protection change failed.", __func__);
#endif // _WIN32
}

NOBODY void Sys_SetFPCW(void);
//{
//}

NOBODY void Sys_PushFPCW_SetHigh(void);
//{
//}

NOBODY void Sys_PopFPCW(void);
//{
//}

NOBODY void MaskExceptions(void);
//{
//}

NOBODY void Sys_Init(void);

void Sys_Sleep(int msec)
{
#ifdef _WIN32
	Sleep(msec);
#else
	usleep(1000 * msec);
#endif // _WIN32
}

NOBODY void Sys_DebugOutStraight(const char *pStr);
//{
//}

void NORETURN Sys_Error(const char *error, ...)
{
	va_list argptr;
	char text[1024];
	static qboolean bReentry;

	va_start(argptr, error);
	Q_vsnprintf(text, ARRAYSIZE(text), error, argptr);
	va_end(argptr);

#ifdef _WIN32
	MessageBox(GetForegroundWindow(), text, "Fatal error - Dedicated server", MB_ICONERROR | MB_OK);
#endif // _WIN32

	if (bReentry)
	{
		fprintf(stderr, "%s\n", text);
		longjmp(host_abortserver, 2);
	}
	bReentry = true;

	if (g_psvs.dll_initialized && gEntityInterface.pfnSys_Error)
		gEntityInterface.pfnSys_Error(text);

	Log_Printf("FATAL ERROR (shutting down): %s\n", text);

#ifdef REHLDS_FIXES
	if (syserror_logfile.string[0] != '\0')
	{
		auto pFile = FS_Open(syserror_logfile.string, "a");
		if (pFile)
		{
			tm *today;
			time_t ltime;
			char szDate[32];

			time(&ltime);
			today = localtime(&ltime);
			strftime(szDate, ARRAYSIZE(szDate) - 1, "L %d/%m/%Y - %H:%M:%S:", today);

			FS_FPrintf(pFile, "%s (map \"%s\") %s\n", szDate, &pr_strings[gGlobalVariables.mapname], text);
			FS_Close(pFile);
		}
	}
#endif // REHLDS_FIXES

	if (g_bIsDedicatedServer)
	{
		if (Launcher_ConsolePrintf)
			Launcher_ConsolePrintf("FATAL ERROR (shutting down): %s\n", text);
		else
			printf("FATAL ERROR (shutting down): %s\n", text);
	}
#ifndef SWDS
	else
	{
		HWND hWnd = 0;
		if (pmainwindow)
			hWnd = *pmainwindow;

		Sys_Printf(text);
		SDL_ShowSimpleMessageBox(MB_ICONERROR | MB_OK, "Fatal Error", text, hWnd);
		VideoMode_IsWindowed();
	}
#endif // SWDS

	//Allahu akbar!
	volatile int *null = 0;
	*null = 0;
	exit(-1);
}

NOXREF void Sys_Warning(const char *pszWarning, ...)
{
	NOXREFCHECK;
	va_list argptr;
	char text[1024];

	va_start(argptr, pszWarning);
	Q_vsnprintf(text, sizeof(text), pszWarning, argptr);
	va_end(argptr);

	Sys_Printf(text);
}

void Sys_Printf(const char *fmt, ...)
{
	char Dest[1024];
	va_list va;

	va_start(va, fmt);
	Q_vsnprintf(Dest, sizeof(Dest), fmt, va);
	va_end(va);

	if (g_bIsDedicatedServer && Launcher_ConsolePrintf)
		Launcher_ConsolePrintf("%s", Dest);

#ifdef _WIN32
	OutputDebugStringA(Dest);
#else
	if (!g_bIsDedicatedServer)
		fprintf(stderr, "%s\n", Dest);
#endif // _WIN32

}

void Sys_Quit(void)
{
	giActive = DLL_CLOSE;
}

#ifdef _WIN32

double EXT_FUNC Sys_FloatTime(void)
{
	unsigned int currentTime;
	int savedOldTime;
	LARGE_INTEGER PerformanceCount;

	static bool s_NeedInit = true;
	static unsigned int s_oldTime = 0;
	static int s_timeNotChangedCounter = 0;

	if (!g_PerfCounterInitialized)
		return 1.0;

	EnterCriticalSection(&g_PerfCounterMutex);
	Sys_FPUCW_Push_Prec64();

	CRehldsPlatformHolder::get()->QueryPerfCounter(&PerformanceCount);
	if (g_PerfCounterShiftRightAmount)
		currentTime = (PerformanceCount.LowPart >> g_PerfCounterShiftRightAmount) | (PerformanceCount.HighPart << (32 - g_PerfCounterShiftRightAmount));
	else
		currentTime = PerformanceCount.LowPart;

	if (!s_NeedInit)
	{
		savedOldTime = s_oldTime;
		if (currentTime <= s_oldTime && s_oldTime - currentTime < 0x10000000)
		{
			s_oldTime = currentTime;
		}
		else
		{
			s_oldTime = currentTime;
			g_CurrentTime = g_CurrentTime + (double)(currentTime - savedOldTime) * g_PerfCounterSlice;
			if (g_CurrentTime == g_StartTime)
			{
				if (s_timeNotChangedCounter >= 100000)
				{
					g_CurrentTime = g_CurrentTime + 1.0;
					s_timeNotChangedCounter = 0;
				}
			}
			else
			{
				s_timeNotChangedCounter = 0;
			}
			g_StartTime = g_CurrentTime;
		}
	}
	else
	{
		s_oldTime = currentTime;
		s_NeedInit = false;
	}

	Sys_FPUCW_Pop_Prec64();
	LeaveCriticalSection(&g_PerfCounterMutex);
	return g_CurrentTime;
}

#else // not _WIN32

double Sys_FloatTime(void)
{
	static struct timespec start_time;
	static bool bInitialized = false;
	struct timespec now;

	if ( !bInitialized )
	{
		bInitialized = true;
		clock_gettime(CLOCK_MONOTONIC, &start_time);
	}
	clock_gettime(CLOCK_MONOTONIC, &now);
	return (now.tv_sec - start_time.tv_sec) + now.tv_nsec * 0.000000001;
}

#endif //_WIN32

// KTP: CLOCK_THREAD_CPUTIME_ID — measures CPU time for THIS thread only.
// If cpu << wall, the kernel descheduled the process. If cpu ≈ wall, actual work.
double Sys_ThreadCpuTime(void)
{
#ifndef _WIN32
	static struct timespec start_cpu;
	static bool bInitialized = false;
	struct timespec now;

	if (!bInitialized)
	{
		bInitialized = true;
		clock_gettime(CLOCK_THREAD_CPUTIME_ID, &start_cpu);
	}
	clock_gettime(CLOCK_THREAD_CPUTIME_ID, &now);
	return (now.tv_sec - start_cpu.tv_sec) + now.tv_nsec * 0.000000001;
#else
	return Sys_FloatTime();
#endif
}

void Dispatch_Substate(int iSubState)
{
	giSubState = iSubState;
}

void GameSetSubState(int iSubState)
{
	if (iSubState & 2)
	{
		Dispatch_Substate(1);
	}
	else if (iSubState != 1)
	{
		Dispatch_Substate(iSubState);
	}
}

void GameSetState(int iState)
{
	giActive = iState;
}

NOBODY void GameSetBackground(qboolean bNewSetting);
//{
//}

qboolean EXT_FUNC Voice_GetClientListening(int iReceiver, int iSender)
{
	--iReceiver;
	--iSender;

	if (iReceiver < 0 || iSender < 0 || iReceiver >= g_psvs.maxclients || iSender >= g_psvs.maxclients)
		return 0;

#ifdef REHLDS_FIXES
	return (g_psvs.clients[iSender].m_VoiceStreams[iReceiver >> 5] & (1 << iReceiver)) != 0;
#else // REHLDS_FIXES
	return (1 << iReceiver) & (g_psvs.clients[iSender].m_VoiceStreams[iReceiver >> 5] != 0);
#endif // REHLDS_FIXES
}

qboolean EXT_FUNC Voice_SetClientListening(int iReceiver, int iSender, qboolean bListen)
{
	--iReceiver;
	--iSender;

	if (iReceiver < 0 || iSender < 0 || iReceiver >= g_psvs.maxclients || iSender >= g_psvs.maxclients)
		return 0;

	uint32 *pDest = g_psvs.clients[iSender].m_VoiceStreams;
	if (bListen)
	{
		pDest[iReceiver >> 5] |= 1 << iReceiver;
	}
	else
	{
		pDest[iReceiver >> 5] &= ~(1 << iReceiver);
	}

	return 1;
}

DISPATCHFUNCTION GetDispatch(char *pname)
{
	int i;
	DISPATCHFUNCTION pDispatch;

	for (i = 0; i < g_iextdllMac; i++)
	{
		pDispatch = (DISPATCHFUNCTION)GetProcAddress((HMODULE)g_rgextdll[i].lDLLHandle, pname);
		if (pDispatch)
		{
			return pDispatch;
		}
	}

	return NULL;
}

const char *FindAddressInTable(extensiondll_t *pDll, uint32 function)
{
#ifdef _WIN32
	for (int i = 0; i < pDll->functionCount; i++)
	{
		if (pDll[i].functionTable->pFunction == function)
		{
			return pDll[i].functionTable->pFunctionName;
		}
	}
#else // _WIN32
	Dl_info addrInfo;
	if (dladdr((void *)function, &addrInfo))
	{
		return addrInfo.dli_sname;
	}
#endif // _WIN32

	return NULL;
}

uint32 FindNameInTable(extensiondll_t *pDll, const char *pName)
{
#ifdef _WIN32
	for (int i = 0; i < pDll->functionCount; i++)
	{
		if (!Q_strcmp(pName, pDll->functionTable[i].pFunctionName))
		{
			return pDll[i].functionTable->pFunction;
		}
	}
	return NULL;
#else
	return (uint32)dlsym(pDll->lDLLHandle, pName);
#endif // _WIN32
}

NOBODY const char *ConvertNameToLocalPlatform(const char *pchInName);
//{
//	char s_szNewName;                                             //  1409
//	{
//		char szTempName;                                      //  1463
//		char *pchAt;                                         //  1464
//		char *pchClassName;                                  //  1465
//		char *pchFunctionName;                               //  1466
//		FindNameInTable(extensiondll_t *pDll,
//				const char *pName);  / //  1483
//		FindNameInTable(extensiondll_t *pDll,
//				const char *pName);   //  1487
//		FindNameInTable(extensiondll_t *pDll,
//				const char *pName);   //  1491
//	}
//}

uint32 EXT_FUNC FunctionFromName(const char *pName)
{
	return 0; //TODO: do we really need to reverse it?
}

const char* EXT_FUNC NameForFunction(uint32 function)
{
	int i;
	const char *pName;

	for (i = 0; i < g_iextdllMac; i++)
	{
		pName = FindAddressInTable(&g_rgextdll[i], function);
		if (pName)
		{
			return pName;
		}
	}

	Con_Printf("Can't find address: %08lx\n", function);
	return NULL;
}

ENTITYINIT GetEntityInit_internal(char *pClassName)
{
	return (ENTITYINIT)GetDispatch(pClassName);
}

ENTITYINIT EXT_FUNC GetEntityInit_api(char *pClassName)
{
	return g_RehldsHookchains.m_GetEntityInit.callChain(GetEntityInit_internal, pClassName);
}

ENTITYINIT GetEntityInit(char *pClassName)
{
	return GetEntityInit_api(pClassName);
}

FIELDIOFUNCTION GetIOFunction(char *pName)
{
	return (FIELDIOFUNCTION)GetDispatch(pName);
}

void DLL_SetModKey(modinfo_t *pinfo, char *pkey, char *pvalue)
{
	if (!Q_stricmp(pkey, "url_info"))
	{
		pinfo->bIsMod = 1;
		Q_strncpy(pinfo->szInfo, pvalue, sizeof(pinfo->szInfo) - 1);
		pinfo->szInfo[sizeof(pinfo->szInfo) - 1] = 0;
	}
	else if (!Q_stricmp(pkey, "url_dl"))
	{
		pinfo->bIsMod = 1;
		Q_strncpy(pinfo->szDL, pvalue, sizeof(pinfo->szDL) - 1);
		pinfo->szDL[sizeof(pinfo->szDL) - 1] = 0;
	}
	else if (!Q_stricmp(pkey, "version"))
	{
		pinfo->bIsMod = 1;
		pinfo->version = Q_atoi(pvalue);
	}
	else if (!Q_stricmp(pkey, "size"))
	{
		pinfo->bIsMod = 1;
		pinfo->size = Q_atoi(pvalue);
	}
	else if (!Q_stricmp(pkey, "svonly"))
	{
		pinfo->bIsMod = 1;
		pinfo->svonly = Q_atoi(pvalue) != 0;
	}
	else if (!Q_stricmp(pkey, "cldll"))
	{
		pinfo->bIsMod = 1;
		pinfo->cldll = Q_atoi(pvalue) != 0;
	}
	else if (!Q_stricmp(pkey, "secure"))
	{
		pinfo->bIsMod = 1;
		pinfo->secure = Q_atoi(pvalue) != 0;
	}
	else if (!Q_stricmp(pkey, "hlversion"))
	{
		Q_strncpy(pinfo->szHLVersion, pvalue, sizeof(pinfo->szHLVersion) - 1);
		pinfo->szHLVersion[sizeof(pinfo->szHLVersion) - 1] = 0;
	}
	else if (!Q_stricmp(pkey, "edicts"))
	{
		pinfo->num_edicts = Q_atoi(pvalue);
		if (pinfo->num_edicts < NUM_EDICTS)
			pinfo->num_edicts = NUM_EDICTS;
	}
	else if (!Q_stricmp(pkey, "crcclientdll"))
	{
		pinfo->bIsMod = 1;
		pinfo->clientcrccheck = Q_atoi(pvalue) != 0;
	}
	else if (!Q_stricmp(pkey, "type"))
	{
		if (!Q_stricmp(pvalue, "singleplayer_only"))
			pinfo->type = SINGLEPLAYER_ONLY;
		else if (!Q_stricmp(pvalue, "multiplayer_only"))
			pinfo->type = MULTIPLAYER_ONLY;
		else
			pinfo->type = BOTH;
	}
	else if (!Q_stricmp(pkey, "fallback_dir"))
	{
		COM_AddDefaultDir(pvalue);
	}

}

void LoadEntityDLLs(const char *szBaseDir)
{
	FileHandle_t hLibListFile;
	unsigned int nFileSize;
	unsigned int nFileSize2;
	char *pszInputStream;
	int nBytesRead;
	char *pStreamPos;
	const char *findfn;
	NEW_DLL_FUNCTIONS_FN pNewAPI;
	APIFUNCTION2 pfnGetAPI2;
	APIFUNCTION pfnGetAPI;
	char szDllFilename[8192];
	char szDllWildcard[260];
	char szDllListFile[260];
	char szValue[256];
	char szKey[64];
	char szGameDir[64];
	int interface_version;

	SV_ResetModInfo();
	g_iextdllMac = 0;
	Q_memset(g_rgextdll, 0, sizeof(g_rgextdll));

	Q_strncpy(szGameDir, com_gamedir, sizeof(szGameDir) - 1);
	if (Q_stricmp(szGameDir, "valve"))
		gmodinfo.bIsMod = 1;

	Q_snprintf(szDllListFile, sizeof(szDllListFile), "%s", "liblist.gam");
	hLibListFile = FS_Open(szDllListFile, "rb");
	if (hLibListFile)
	{
		nFileSize = FS_Size(hLibListFile);
		nFileSize2 = nFileSize;
		if (!nFileSize || (signed int)nFileSize > 262144)
			Sys_Error("%s: Game listing file size is bogus [%s: size %i]", __func__, "liblist.gam", nFileSize);

		pszInputStream = (char *)Mem_Malloc(nFileSize + 1);
		if (!pszInputStream)
			Sys_Error("%s: Could not allocate space for game listing file of %i bytes", __func__, nFileSize2 + 1);

		nBytesRead = FS_Read(pszInputStream, nFileSize2, 1, hLibListFile);
		if (nBytesRead != nFileSize2)
			Sys_Error("%s: Error reading in game listing file, expected %i bytes, read %i", __func__, nFileSize2, nBytesRead);

		pszInputStream[nFileSize2] = 0;
		pStreamPos = pszInputStream;
		com_ignorecolons = 1;
		while (1)
		{
			pStreamPos = COM_Parse(pStreamPos);
			if (Q_strlen(com_token) <= 0)
				break;

			Q_strncpy(szKey, com_token, sizeof(szKey) - 1);
			szKey[sizeof(szKey) - 1] = 0;
			pStreamPos = COM_Parse(pStreamPos);
			Q_strncpy(szValue, com_token, sizeof(szValue) - 1);
			szValue[sizeof(szValue) - 1] = 0;
#ifdef _WIN32
			if (Q_stricmp(szKey, "gamedll"))
#else // _WIN32
			if (Q_stricmp(szKey, "gamedll_linux"))
#endif // _WIN32
			{
				DLL_SetModKey(&gmodinfo, szKey, szValue);
			}
			else
			{
				int index = COM_CheckParm("-dll");
				if (index && index < com_argc - 1)
				{
					Q_strncpy(szValue, com_argv[index + 1], sizeof(szValue) - 1);
					szValue[sizeof(szValue) - 1] = 0;
				}
#ifdef REHLDS_FIXES
				char *value_extension = Q_strrchr(szValue, '.');
#ifdef _WIN32
				if (value_extension && Q_strcmp(value_extension, ".dll") == 0)
#else // _WIN32
				if (value_extension && Q_strcmp(value_extension, ".so") == 0)
#endif // _WIN32

#else // REHLDS_FIXES
#ifdef _WIN32
				if (Q_strstr(szValue, ".dll"))
#else // _WIN32
				if (Q_strstr(szValue, ".so"))
#endif // _WIN32

#endif // REHLDS_FIXES
				{
					FS_GetLocalPath(szValue, szDllFilename, sizeof(szDllFilename));
					Con_DPrintf("\nAdding:  %s/%s\n", szGameDir, szValue);
					LoadThisDll(szDllFilename);
					// KTP: ktp_door_reversal_guard runs only on the game DLL it was read from.
					KTP_DoorGuardNoteGameDll(szDllFilename);
				}
				else
				{
					Con_DPrintf("Skipping non-dll:  %s\n", szValue);
				}
			}
		}
		com_ignorecolons = 0;
		Mem_Free(pszInputStream);
		FS_Close(hLibListFile);
	}
	else
	{
#ifdef _WIN32
		Q_snprintf(szDllWildcard, sizeof(szDllWildcard), "%s\\*.dll", "valve\\dlls");
#else // _WIN32
		Q_snprintf(szDllWildcard, sizeof(szDllWildcard), "%s\\*.so", "valve\\dlls");
#endif // _WIN32
		for (findfn = Sys_FindFirst(szDllWildcard, 0); findfn; findfn = Sys_FindNext(0))
		{
			Q_snprintf(szDllFilename, sizeof(szDllWildcard), "%s/%s/%s", szBaseDir, "valve\\dlls", findfn);
			LoadThisDll(szDllFilename);
		}
		Sys_FindClose();
	}
	gNewDLLFunctions.pfnOnFreeEntPrivateData = NULL;
	gNewDLLFunctions.pfnGameShutdown = NULL;
	gNewDLLFunctions.pfnShouldCollide = NULL;
	gNewDLLFunctions.pfnCvarValue = NULL;
	gNewDLLFunctions.pfnCvarValue2 = NULL;
	pNewAPI = (NEW_DLL_FUNCTIONS_FN)GetDispatch("GetNewDLLFunctions");
	if (pNewAPI)
	{
		interface_version = NEW_DLL_FUNCTIONS_VERSION;
		pNewAPI(&gNewDLLFunctions, &interface_version);
	}

	pfnGetAPI2 = (APIFUNCTION2)GetDispatch("GetEntityAPI2");
	if (pfnGetAPI2)
	{
		interface_version = INTERFACE_VERSION;
		if (!pfnGetAPI2(&gEntityInterface, &interface_version))
		{
			Con_Printf("==================\n");
			Con_Printf("Game DLL version mismatch\n");
			Con_Printf("DLL version is %i, engine version is %i\n", interface_version, INTERFACE_VERSION);
			if (interface_version <= INTERFACE_VERSION)
				Con_Printf("The game DLL for %s appears to be outdated, check for updates\n", szGameDir);
			else
				Con_Printf("Engine appears to be outdated, check for updates\n");
			Con_Printf("==================\n");
			Host_Error("\n");
		}
	}
	else
	{
		pfnGetAPI = (APIFUNCTION)GetDispatch("GetEntityAPI");
		if (!pfnGetAPI)
			Host_Error("Couldn't get DLL API from %s!", szDllFilename);
		interface_version = INTERFACE_VERSION;
		if (!pfnGetAPI(&gEntityInterface, interface_version))
		{
			Con_Printf("==================\n");
			Con_Printf("Game DLL version mismatch\n");
			Con_Printf("The game DLL for %s appears to be outdated, check for updates\n", szGameDir);
			Con_Printf("==================\n");
			Host_Error("\n");
		}
	}

	Con_DPrintf("Dll loaded for %s %s\n", gmodinfo.bIsMod ? "mod" : "game", gEntityInterface.pfnGetGameDescription());

	// KTP: Load extension DLLs after game DLL
	LoadExtensionDLLs();
}

// KTP Custom: Load extension DLLs from config file
// This allows loading modules like AMXX Lite without Metamod
void LoadExtensionDLLs(void)
{
	FileHandle_t hExtFile;
	char szExtListFile[260];
	char szLine[512];
	char szDllPath[512];
	char szFullPath[512];

	// KTP: named plugin APIs the engine itself provides, registered before any
	// extension can look one up.
	KTP_RewindRegisterApi();

	// Look for extension config file
	Q_snprintf(szExtListFile, sizeof(szExtListFile), "%s/addons/extensions.ini", com_gamedir);

	hExtFile = FS_Open(szExtListFile, "r");
	if (!hExtFile)
	{
		// Try alternate location
		Q_snprintf(szExtListFile, sizeof(szExtListFile), "addons/extensions.ini");
		hExtFile = FS_Open(szExtListFile, "r");
	}

	if (!hExtFile)
	{
		// No extensions config - that's fine
		return;
	}

	Con_Printf("KTP-REHLDS: Loading extension DLLs from %s\n", szExtListFile);

	while (FS_ReadLine(szLine, sizeof(szLine) - 1, hExtFile))
	{
		// Skip empty lines and comments
		char *pLine = szLine;

		// Trim leading whitespace
		while (*pLine == ' ' || *pLine == '\t')
			pLine++;

		// Skip comments (';', '#', "//") and empty lines. A lone '/' is an
		// absolute Unix path, not a comment — a single-slash test here used
		// to silently skip absolute entries.
		if (*pLine == ';' || *pLine == '#' || (pLine[0] == '/' && pLine[1] == '/') || *pLine == '\0' || *pLine == '\n' || *pLine == '\r')
			continue;

		// Remove trailing whitespace/newlines
		size_t len = Q_strlen(pLine);
		while (len > 0 && (pLine[len - 1] == '\n' || pLine[len - 1] == '\r' || pLine[len - 1] == ' ' || pLine[len - 1] == '\t'))
		{
			pLine[--len] = '\0';
		}

		if (len == 0)
			continue;

		// Build full path
		Q_strncpy(szDllPath, pLine, sizeof(szDllPath) - 1);
		szDllPath[sizeof(szDllPath) - 1] = '\0';

		// Check if path is relative or absolute
		if (szDllPath[0] == '/' || (szDllPath[0] != '\0' && szDllPath[1] == ':'))
		{
			// Absolute path
			Q_strncpy(szFullPath, szDllPath, sizeof(szFullPath) - 1);
		}
		else
		{
			// Relative to game directory
			Q_snprintf(szFullPath, sizeof(szFullPath), "%s/%s", com_gamedir, szDllPath);
		}

		Con_Printf("KTP-REHLDS: Loading extension: %s\n", szFullPath);
		LoadExtensionDll(szFullPath);
	}

	FS_Close(hExtFile);
}

// Load a single extension DLL
void LoadExtensionDll(const char *szDllFilename)
{
#ifdef _WIN32
	typedef void(__stdcall *PFN_GiveFnptrsToDll)(enginefuncs_t *, globalvars_t *);
#else
	typedef void(__cdecl *PFN_GiveFnptrsToDll)(enginefuncs_t *, globalvars_t *);
#endif

	PFN_GiveFnptrsToDll pfnGiveFnptrsToDll;
	NEW_DLL_FUNCTIONS_FN pNewAPI;
	extensiondll_t *pextdll;
	int interface_version;

#ifdef _WIN32
	HMODULE hDLL = LoadWindowsDLL(szDllFilename);
	if (!hDLL)
	{
		Con_Printf("KTP-REHLDS: LoadLibrary failed on extension %s (%d)\n", szDllFilename, GetLastError());
		return;
	}
#else
	void *hDLL = dlopen(szDllFilename, RTLD_NOW);
	if (!hDLL)
	{
		Con_Printf("KTP-REHLDS: dlopen failed on extension %s: %s\n", szDllFilename, dlerror());
		return;
	}
#endif

	// Get GiveFnptrsToDll
#ifdef _WIN32
	pfnGiveFnptrsToDll = (PFN_GiveFnptrsToDll)GetProcAddress(hDLL, "GiveFnptrsToDll");
#else
	pfnGiveFnptrsToDll = (PFN_GiveFnptrsToDll)dlsym(hDLL, "GiveFnptrsToDll");
#endif

	if (!pfnGiveFnptrsToDll)
	{
		Con_Printf("KTP-REHLDS: Extension %s missing GiveFnptrsToDll export\n", szDllFilename);
#ifdef _WIN32
		FreeLibrary(hDLL);
#else
		dlclose(hDLL);
#endif
		return;
	}

	// Check if we have room
	if (g_iextdllMac >= MAX_EXTENSION_DLL)
	{
		Con_Printf("KTP-REHLDS: Too many extension DLLs, ignoring %s\n", szDllFilename);
#ifdef _WIN32
		FreeLibrary(hDLL);
#else
		dlclose(hDLL);
#endif
		return;
	}

	// Call GiveFnptrsToDll
	Con_Printf("KTP-REHLDS: Calling GiveFnptrsToDll for extension: %s\n", szDllFilename);
	pfnGiveFnptrsToDll(&g_engfuncsExportedToDlls, &gGlobalVariables);

	// Register extension
	pextdll = &g_rgextdll[g_iextdllMac++];
	Q_memset(pextdll, 0, sizeof(*pextdll));
	pextdll->lDLLHandle = hDLL;

	// Check for GetNewDLLFunctions
#ifdef _WIN32
	pNewAPI = (NEW_DLL_FUNCTIONS_FN)GetProcAddress((HMODULE)hDLL, "GetNewDLLFunctions");
#else
	pNewAPI = (NEW_DLL_FUNCTIONS_FN)dlsym(hDLL, "GetNewDLLFunctions");
#endif

	if (pNewAPI)
	{
		NEW_DLL_FUNCTIONS extNewFuncs;
		Q_memset(&extNewFuncs, 0, sizeof(extNewFuncs));
		interface_version = NEW_DLL_FUNCTIONS_VERSION;

		if (pNewAPI(&extNewFuncs, &interface_version))
		{
			// Merge extension's NEW_DLL_FUNCTIONS with global
			// Only override if extension provides the function
			if (extNewFuncs.pfnOnFreeEntPrivateData && !gNewDLLFunctions.pfnOnFreeEntPrivateData)
				gNewDLLFunctions.pfnOnFreeEntPrivateData = extNewFuncs.pfnOnFreeEntPrivateData;
			if (extNewFuncs.pfnGameShutdown && !gNewDLLFunctions.pfnGameShutdown)
				gNewDLLFunctions.pfnGameShutdown = extNewFuncs.pfnGameShutdown;
			if (extNewFuncs.pfnShouldCollide && !gNewDLLFunctions.pfnShouldCollide)
				gNewDLLFunctions.pfnShouldCollide = extNewFuncs.pfnShouldCollide;
			if (extNewFuncs.pfnCvarValue && !gNewDLLFunctions.pfnCvarValue)
				gNewDLLFunctions.pfnCvarValue = extNewFuncs.pfnCvarValue;
			if (extNewFuncs.pfnCvarValue2 && !gNewDLLFunctions.pfnCvarValue2)
				gNewDLLFunctions.pfnCvarValue2 = extNewFuncs.pfnCvarValue2;
			if (extNewFuncs.pfnClientCvarChanged && !gNewDLLFunctions.pfnClientCvarChanged)
				gNewDLLFunctions.pfnClientCvarChanged = extNewFuncs.pfnClientCvarChanged;

			Con_Printf("KTP-REHLDS: Extension %s registered NEW_DLL_FUNCTIONS\n", szDllFilename);
		}
	}

	Con_Printf("KTP-REHLDS: Extension loaded: %s\n", szDllFilename);

	unsigned char extDigest[16];
	Con_Printf("KTP-REHLDS: extension md5 %s, %s\n",
		KTP_DoorGuardHashFile(szDllFilename, extDigest) ? MD5_Print(extDigest) : "unreadable", szDllFilename);

	// KTP: bump the deploy sentinel — every failure path above returns
	// before this line, so the cvar counts only fully-registered extensions.
	// DirectSet skips Cvar_HookVariable firing, which is fine here: nothing
	// can have hooked this cvar yet (extensions are loading right now).
	extern cvar_t ktp_extension_loaded;
	char szExtCount[16];
	Q_snprintf(szExtCount, sizeof(szExtCount), "%d", (int)ktp_extension_loaded.value + 1);
	Cvar_DirectSet(&ktp_extension_loaded, szExtCount);
}

#ifdef _WIN32
HMODULE LoadWindowsDLL(LPCSTR lpLibFileName)
{
	if (!lpLibFileName)
		return NULL;

	FS_GetLocalCopy(lpLibFileName);
	return LoadLibraryA(lpLibFileName);
}
#endif //_WIN32

void LoadThisDll(const char *szDllFilename)
{
#ifdef _WIN32
	typedef void(__stdcall *PFN_GiveFnptrsToDll)(enginefuncs_t *, globalvars_t *);
#else
	typedef void(__cdecl *PFN_GiveFnptrsToDll)(enginefuncs_t *, globalvars_t *);
#endif // _WIN32
	PFN_GiveFnptrsToDll pfnGiveFnptrsToDll;
	extensiondll_t *pextdll;

#ifdef _WIN32
	HMODULE hDLL = LoadWindowsDLL(szDllFilename);
	if (!hDLL)
	{
		Con_Printf("LoadLibrary failed on %s (%d)\n", szDllFilename, GetLastError());
		goto IgnoreThisDLL;
	}
#else // _WIN32
// KTP: Removed RTLD_DEEPBIND as it causes issues with Metamod function pointer passing
// RTLD_DEEPBIND changes symbol resolution order which breaks DoD wall penetration when
// using Metamod with ReHLDS
#ifdef REHLDS_FIXES
	void *hDLL = dlopen(szDllFilename, RTLD_NOW | RTLD_LOCAL);
#else // REHLDS_FIXES
	void *hDLL = dlopen(szDllFilename, RTLD_NOW);
#endif // REHLDS_FIXES
	if (!hDLL)
	{
		Con_Printf("LoadLibrary failed on %s: %s\n", szDllFilename, dlerror());
		goto IgnoreThisDLL;
	}
#endif


#ifdef _WIN32
	pfnGiveFnptrsToDll = (PFN_GiveFnptrsToDll)GetProcAddress(hDLL, "GiveFnptrsToDll");
#else
	pfnGiveFnptrsToDll = (PFN_GiveFnptrsToDll) dlsym(hDLL, "GiveFnptrsToDll");
#endif // _WIN32

	if (pfnGiveFnptrsToDll == NULL)
	{
		Con_Printf("Couldn't get GiveFnptrsToDll in %s\n", szDllFilename);
		goto IgnoreThisDLL;
	}

#ifdef REHLDS_API
	MessageManager().Init();
#endif

	pfnGiveFnptrsToDll(&g_engfuncsExportedToDlls, &gGlobalVariables);
	if (g_iextdllMac == MAX_EXTENSION_DLL)
	{
		Con_Printf("Too many DLLs, ignoring remainder\n");
		goto IgnoreThisDLL;
	}

	pextdll = &g_rgextdll[g_iextdllMac++];
	Q_memset(pextdll, 0, sizeof(*pextdll));
	pextdll->lDLLHandle = hDLL;
	return;

IgnoreThisDLL:
	if (hDLL)
	{
#ifdef _WIN32
		FreeLibrary(hDLL);
#else
		dlclose(hDLL);
#endif // _WIN32
	}
}

// KTP: defined in rehlds/hookchains_impl.cpp — empties every hookchain
// registry so no post-dlclose chain call jumps into an unmapped extension.
void KTP_ClearAllHooks();

void ReleaseEntityDlls(void)
{
	extensiondll_t *pextdll;
	extensiondll_t *pextdllMac;

	if (!g_psvs.dll_initialized)
		return;

	FreeAllEntPrivateData();

	if (gNewDLLFunctions.pfnGameShutdown)
		gNewDLLFunctions.pfnGameShutdown();

	Cvar_UnlinkExternals();

	// KTP: give each extension a shutdown callback BEFORE any dlclose.
	// pfnGameShutdown reaches only the game DLL, and Meta_Detach never runs
	// in extension mode, so modules dlopened inside ktpamx (dodx/reapi/
	// amxxcurl) otherwise get no teardown until exit-time destructors run —
	// by which point ktpamx's MF_* surface is already unmapped (the CHI1
	// shutdown-segfault class). Optional export: absent = silent no-op.
	// IMPLEMENTOR CONTRACT: Host_Shutdown has already run Cmd_Shutdown /
	// Cvar_Shutdown / NET_Shutdown by now — the callback must not touch
	// cvars, engine commands, or engine networking. Con_Printf and
	// Log_Printf are safe (log writer joins after this). A dll listed twice
	// in extensions.ini (config error) is registered twice and gets the
	// callback twice — it must tolerate a repeat call.
	pextdll = &g_rgextdll[0];
	pextdllMac = &g_rgextdll[g_iextdllMac];
	while (pextdll < pextdllMac)
	{
		if (pextdll->lDLLHandle)
		{
			typedef void (*ktp_ext_shutdown_t)(void);
			ktp_ext_shutdown_t pfnShutdown;
#ifdef _WIN32
			pfnShutdown = (ktp_ext_shutdown_t)GetProcAddress((HMODULE)pextdll->lDLLHandle, "KTP_ExtensionShutdown");
#else
			pfnShutdown = (ktp_ext_shutdown_t)dlsym(pextdll->lDLLHandle, "KTP_ExtensionShutdown");
#endif // _WIN32
			if (pfnShutdown)
			{
				Con_Printf("KTP: calling KTP_ExtensionShutdown for extension dll\n");
				pfnShutdown();
			}
		}
		pextdll++;
	}

	// KTP: safety net independent of any extension's shutdown behavior — empty
	// every ReHLDS hookchain registry BEFORE the dlclose loop. Extension
	// modules register hooks but (no Metamod) never detach at shutdown, so
	// their hook pointers would otherwise stay live in the registries after
	// their code pages are unmapped below; a chain firing during the rest of
	// Host_Shutdown would then jump into freed memory (the CHI1 shutdown class,
	// generalized). After this, every chain calls only the engine original.
	KTP_ClearAllHooks();

	pextdll = &g_rgextdll[0];

	while (pextdll < pextdllMac)
	{
#ifdef _WIN32
		FreeLibrary((HMODULE)pextdll->lDLLHandle);
#else
		dlclose(pextdll->lDLLHandle);
#endif // _WIN32

		pextdll->lDLLHandle = NULL;
		if (pextdll->functionTable)
		{
			Mem_Free((void *)pextdll->functionTable);
			pextdll->functionTable = NULL;
		}
		pextdll++;
	}
	g_psvs.dll_initialized = FALSE;

	// KTP: ktp_extension_loaded is NOT reset here — Cvar_Shutdown already
	// ran (Host_Shutdown order), and DLL load is once-per-process (latched
	// by dll_initialized). If an intra-process reload cycle is ever
	// introduced, reset the sentinel at a point where the cvar system is
	// still alive.
}

void EXT_FUNC EngineFprintf(void *pfile, const char *szFmt, ...)
{
	AlertMessage(at_console, "EngineFprintf:  Obsolete API\n");
}

// KTP: Internal AlertMessage implementation for hookchain
void EXT_FUNC AlertMessage_internal(ALERT_TYPE atype, const char *szOut)
{
	if (atype == at_logged && g_psvs.maxclients > 1)
	{
		Log_Printf("%s", szOut);
		return;
	}

	if (!developer.value)
		return;

	if (atype == at_aiconsole && developer.value < 2)
		return;

	switch (atype)
	{
	case at_notice:
		Con_Printf("NOTE:  %s", szOut);
		break;
	case at_console:
	case at_aiconsole:
		Con_Printf("%s", szOut);
		break;
	case at_warning:
		Con_Printf("WARNING:  %s", szOut);
		break;
	case at_error:
		Con_Printf("ERROR:  %s", szOut);
		break;
	default:
		break;
	}
}

void EXT_FUNC AlertMessage(ALERT_TYPE atype, const char *szFmt, ...)
{
	char szOut[2048];
	va_list argptr;

	va_start(argptr, szFmt);
	Q_vsnprintf(szOut, sizeof(szOut), szFmt, argptr);
	va_end(argptr);

	// KTP: Call through hookchain to allow AMXX extension mode to intercept log messages
	g_RehldsHookchains.m_AlertMessage.callChain(AlertMessage_internal, atype, szOut);
}

NOXREF void Sys_SplitPath(const char *path, char *drive, char *dir, char *fname, char *ext)
{
	NOXREFCHECK;
#ifdef _WIN32
	_splitpath(path, drive, dir, fname, ext);
#else // _WIN32

	char *p;
	char *last_slash = NULL;
	char *dot = NULL;
	unsigned int len;

	if (path[0] && path[1] == ':')
	{
		if (drive)
		{
			Q_strncpy(drive, path, 2);
			drive[2] = 0;
		}
		path += 2;
	}
	else if (drive)
		drive[0] = 0;

	for (p = (char *)path; *p; p++)
	{
		if (*p == '\\' || *p == '/')
			last_slash = ++p;
	}

	if (last_slash)
	{
		if (dir)
		{
			len = (unsigned int)(last_slash - path);
			if (len > 0xFF)
				len = 0xFF;

			Q_strncpy(dir, path, len);
			dir[len] = 0;
		}
		path = last_slash;
	}
	else if (dir)
		dir[0] = 0;

	for (p = (char *)path; *p; p++)
	{
		if (*p == '.')
			dot = p;
	}

	if (!dot)
		dot = p;

	if (fname)
	{
		len = (unsigned int)(dot - path);
		if (len > 0xFF)
			len = 0xFF;

		Q_strncpy(fname, path, len);
		fname[len] = 0;
	}

	if (ext)
	{
		len = (unsigned int)(dot - path);
		if (len > 0xFF)
			len = 0xFF;

		Q_strncpy(ext, dot, len);
		ext[len] = 0;
	}

#endif // _WIN32
}

void Con_Debug_f(void)
{
	if (con_debuglog)
	{
		Con_Printf("condebug disabled\n");
		con_debuglog = FALSE;
	}
	else
	{
		con_debuglog = TRUE;
		Con_Printf("condebug enabled\n");
	}
}

void Con_Init(void)
{
	con_debuglog = COM_CheckParm("-condebug");
	Con_DPrintf("Console initialized.\n");
	Cmd_AddCommand("condebug", Con_Debug_f);
}

static bool KTP_IsGameThread(void);

// KTP: Persistent-fd variant of the original open/write/close-per-line path.
// Stock code called FS_Open("at") + FS_FPrintf + FS_Close on EVERY log line,
// which is ~3 syscalls per line. Under -condebug (default on KTP servers for
// HLStatsX tailing) + mp_logecho=1 this is the noisiest IO path in the engine
// — KTP_PROFILE alone emits 11+ lines per 10s interval, each going through
// this function. Keep the file handle open for the server's lifetime and
// flush after each line so HLStatsX's tail-based parser sees new lines
// immediately (same observable behavior as the old close-after-every-line
// semantics, minus the open/close syscall pair).
//
// Reached off the game thread: Con_Printf_internal's else-branch is the
// ordinary destination for any print made while no rcon redirect is active, and
// the only one a background thread can take — which the Steam thread does on
// every failed sendto() (net_ws.cpp, ca_dedicated branch). A thread check here
// would only discard that diagnostic, so the write is made safe instead:
//   - the format buffer is on the stack, not one static two threads interleave;
//   - the handle is published once with release/acquire and never reopened, so
//     no thread can close a handle another is writing through;
//   - FS_Open/FS_Close stay on the game thread: they walk the search paths and
//     mutate the filesystem's open-file list, and are not thread-safe against a
//     main-thread map load. Writing is NOT the same — FS_FPrintf and FS_Flush
//     reach only this handle's own FILE*, so they are exactly as thread-safe as
//     the stdio calls underneath them, and no handoff to raw stdio is needed.
// ⚠ Do NOT "resolve the path and fopen it" instead: FS_Open("at") writes to the
// first search path that allows writing, while FS_GetLocalPath returns the first
// one a stat HITS, pack files included — so that swap can silently move the file
// HLStatsX tails, or hand back a path inside a .pak that fopen cannot open.
// The off-thread guarantee holds for a thread joined before the filesystem is
// released; one that outlives it writes through a dead handle, as it always did.
#ifdef _WIN32
static std::atomic<int> s_condbgFd(-1);
#else
static std::atomic<FileHandle_t> s_condbgFh(nullptr);
#endif
// Game thread writes this before publishing the handle and never again, so an
// acquire-load of the handle makes it stable for every other reader.
static char s_condbgName[MAX_PATH] = {0};
// Lines lost: a background thread printed before the handle existed, the open
// failed, or the write did. Printed on the [KTP_PROFILE] io: line; lifetime, not
// per-interval — a drop with no counter reads the same as no drop, and a
// qconsole.log that is never written must not report zero.
std::atomic<uint32> g_ktp_condbg_drops(0);

void Con_DebugLog(const char *file, const char *fmt, ...)
{
	va_list argptr;
	char data[8192];

	va_start(argptr, fmt);
	Q_vsnprintf(data, sizeof(data), fmt, argptr);
	va_end(argptr);

	data[sizeof(data) - 1] = 0;

#ifdef _WIN32

	int fd = s_condbgFd.load(std::memory_order_acquire);
	if (fd < 0)
	{
		if (!KTP_IsGameThread())
		{
			g_ktp_condbg_drops.fetch_add(1, std::memory_order_relaxed);
			return;
		}
		// Retried per line until it succeeds, exactly as the stock path was: the
		// first Con_Printf can precede a usable filesystem, and latching a single
		// early failure would silently kill qconsole.log for the whole session.
		fd = _open(file, _O_WRONLY | _O_APPEND | _O_CREAT, _S_IREAD | _S_IWRITE);
		if (fd < 0)
		{
			g_ktp_condbg_drops.fetch_add(1, std::memory_order_relaxed);
			return;
		}
		Q_strlcpy(s_condbgName, file, sizeof(s_condbgName));
		s_condbgFd.store(fd, std::memory_order_release);
	}
	else if (Q_strcmp(s_condbgName, file) != 0)
	{
		// No shipped caller reaches this — every one passes "qconsole.log".
		// A second destination gets a per-line open/write/close rather than a
		// reopen, because reopening frees a handle another thread may be inside.
		// Opens the same way the cached path does, so both land in one place.
		if (!KTP_IsGameThread())
		{
			g_ktp_condbg_drops.fetch_add(1, std::memory_order_relaxed);
			return;
		}
		int once = _open(file, _O_WRONLY | _O_APPEND | _O_CREAT, _S_IREAD | _S_IWRITE);
		if (once < 0)
		{
			g_ktp_condbg_drops.fetch_add(1, std::memory_order_relaxed);
			return;
		}
		_write(once, data, Q_strlen(data));
		_close(once);
		return;
	}

	int len = Q_strlen(data);
	// Win32 _write is unbuffered at the CRT level, so no explicit flush needed
	// to make the bytes visible to a concurrent reader of the same file.
	_write(fd, data, len);

#else // _WIN32

	FileHandle_t fh = s_condbgFh.load(std::memory_order_acquire);
	if (!fh)
	{
		if (!KTP_IsGameThread())
		{
			g_ktp_condbg_drops.fetch_add(1, std::memory_order_relaxed);
			return;
		}
		// Retried per line until it succeeds, exactly as the stock path was: the
		// first Con_Printf can precede a usable filesystem, and latching a single
		// early failure would silently kill qconsole.log for the whole session.
		fh = FS_Open(file, "at");
		if (!fh)
		{
			g_ktp_condbg_drops.fetch_add(1, std::memory_order_relaxed);
			return;
		}
		Q_strlcpy(s_condbgName, file, sizeof(s_condbgName));
		s_condbgFh.store(fh, std::memory_order_release);
	}
	else if (Q_strcmp(s_condbgName, file) != 0)
	{
		// See the _WIN32 twin above: stock per-line path, game thread only.
		if (!KTP_IsGameThread())
		{
			g_ktp_condbg_drops.fetch_add(1, std::memory_order_relaxed);
			return;
		}
		FileHandle_t once = FS_Open(file, "at");
		if (!once)
		{
			g_ktp_condbg_drops.fetch_add(1, std::memory_order_relaxed);
			return;
		}
		FS_FPrintf(once, "%s", data);
		FS_Close(once);
		return;
	}

	// Reaches only this handle's FILE*, so stdio's own lock serialises the two
	// threads. The printf and the flush are not atomic as a pair, so a print with
	// no trailing newline can still be split — as it could before this change.
	if (FS_FPrintf(fh, "%s", data) < 0)
		g_ktp_condbg_drops.fetch_add(1, std::memory_order_relaxed);
	// Flush to kernel so tail-based readers (HLStatsX) see new lines without
	// having to wait for the default 4KB stdio buffer to fill. Cheap: one
	// write() syscall instead of open()+write()+close() per line.
	FS_Flush(fh);

#endif // _WIN32
}

// KTP: I/O timing for the profiler — covers the stdout (tmux pty) write and
// the qconsole.log condebug flush, both of which can block on backpressure.
extern bool g_ktp_profiling_enabled;
// Atomic us: Con_Printf runs on background threads too (see the definition).
extern std::atomic<uint32> g_ktp_conio_frame_us;  // accumulated Con_Printf time this frame
extern std::atomic<uint32> g_ktp_conio_worst_us;  // worst single Con_Printf this interval

void Con_Printf(const char *fmt, ...)
{
	char Dest[4096];
	va_list va;

	va_start(va, fmt);
	Q_vsnprintf(Dest, sizeof(Dest), fmt, va);
	va_end(va);

	double ktp_con_t0 = 0.0;
	bool ktp_con_prof = g_ktp_profiling_enabled;
	if (ktp_con_prof) ktp_con_t0 = Sys_FloatTime();

	// KTP: hook handlers are plugin code, which must not run on the Steam or net thread.
	if (KTP_IsGameThread())
		g_RehldsHookchains.m_Con_Printf.callChain(Con_Printf_internal, Dest);
	else
		Con_Printf_internal(Dest);

	if (ktp_con_prof)
	{
		double ktp_con_dt = Sys_FloatTime() - ktp_con_t0;
		// Truncates: a sub-microsecond call records 0, so a burst of cheap prints
		// under-reports. Deliberate — the tripwire watches millisecond stalls.
		uint32 ktp_con_us = (uint32)(ktp_con_dt * 1000000.0);
		g_ktp_conio_frame_us.fetch_add(ktp_con_us, std::memory_order_relaxed);
		// Load/compare/store, same benign race as g_ktp_fileq_worst_us: a lost
		// sample is possible, a torn read is not.
		if (ktp_con_us > g_ktp_conio_worst_us.load(std::memory_order_relaxed))
			g_ktp_conio_worst_us.store(ktp_con_us, std::memory_order_relaxed);
	}
}

// KTP: Con_Printf was main-thread-only by construction until the Steam (.913) and
// -netthread receive threads started reaching it on sendto error paths. The rcon
// redirect buffer below is unsynchronized and SV_FlushRedirect can send a packet,
// so a background-thread diagnostic could corrupt or steal an operator's rcon reply.
// The rcon caller never sees that diagnostic, and the console only sees it at the
// default sv_rcon_condebug 1 — set it to 0 and an off-thread line emitted inside a
// redirect window survives only in qconsole.log, and only under -condebug.
#ifdef _WIN32
static DWORD s_ktpGameThreadId = 0;
void KTP_MarkGameThread(void) { s_ktpGameThreadId = GetCurrentThreadId(); }
static bool KTP_IsGameThread(void) { return s_ktpGameThreadId == 0 || GetCurrentThreadId() == s_ktpGameThreadId; }
#else
static pthread_t s_ktpGameThread;
static bool s_ktpGameThreadSet = false;
void KTP_MarkGameThread(void) { s_ktpGameThread = pthread_self(); s_ktpGameThreadSet = true; }
static bool KTP_IsGameThread(void) { return !s_ktpGameThreadSet || pthread_equal(pthread_self(), s_ktpGameThread); }
#endif

// KTP: a command run over rcon can print the password (a bare `rcon_password` does), and the
// console copy of rcon output lands in console.log. The rcon sender's reply keeps it.
static void KTP_EchoToConsole(const char *Dest)
{
	const char *pw = rcon_password.string;
	bool scrub = sv_redirected != RD_NONE && KTP_IsGameThread() && pw && pw[0] && Q_strstr(Dest, pw);
	if (!scrub)
	{
		Sys_Printf("%s", Dest);
		return;
	}

	char scrubbed[4096];
	SV_KtpScrubSecret(Dest, pw, scrubbed, sizeof(scrubbed));
	Sys_Printf("%s", scrubbed);
}

void EXT_FUNC Con_Printf_internal(const char *Dest)
{
#ifdef REHLDS_FLIGHT_REC
	FR_Log("REHLDS_CON", Dest);
#endif

#ifdef REHLDS_FIXES
	if (sv_redirected == RD_NONE || sv_rcon_condebug.value > 0.0f)
#endif
	{
		KTP_EchoToConsole(Dest);
	}

	if (sv_redirected && KTP_IsGameThread())
	{
		if ((Q_strlen(outputbuf) + Q_strlen(Dest)) > sizeof(outputbuf) - 1)
			SV_FlushRedirect();
		Q_strncat(outputbuf, Dest, sizeof(outputbuf) - 1);
	}
	else
	{
		if (con_debuglog)
			Con_DebugLog("qconsole.log", "%s", Dest);
#ifndef SWDS
		if (host_initialized && con_initialized && g_pcls.state)
		{
			if (developer.value != 0.0f)
			{
				Q_strncpy(g_szNotifyAreaString, msg, 255);
				g_szNotifyAreaString[255] = 0;
				*con_times = realtime;
			}
			VGuiWrap2_ConPrintf(msg);
		}
#endif // SWDS
	}
}

void Con_SafePrintf(const char *fmt, ...)
{
	va_list argptr;
	va_start(argptr, fmt);

#ifdef _WIN32
	char Dest[1024];
	Q_vsnprintf(Dest, sizeof(Dest), fmt, argptr);
	va_end(argptr);
	Con_Printf("%s", Dest);
#else
	vfprintf(stdout, fmt, argptr);
	va_end(argptr);
	fflush(stdout);
#endif // _WIN32
}

#if defined(REHLDS_FIXES) && defined(REHLDS_FLIGHT_REC)
// Always print debug logs to the flight recorder
void EXT_FUNC Con_DPrintf(const char *fmt, ...)
{
	char Dest[4096];
	va_list argptr;
	va_start(argptr, fmt);
	Q_vsnprintf(Dest, sizeof(Dest), fmt, argptr);
	va_end(argptr);

	FR_Log("REHLDS_CONDBG", Dest);

	if (developer.value != 0.0f)
	{
#ifdef _WIN32
		OutputDebugStringA(Dest);
		if (con_debuglog)
			Con_DebugLog("qconsole.log", "%s", Dest);
#else
		vfprintf(stdout, fmt, argptr);
		fflush(stdout);
#endif // _WIN32
	}
}

#else // defined(REHLDS_FIXES) and defined(REHLDS_FLIGHT_REC)

void EXT_FUNC Con_DPrintf(const char *fmt, ...)
{
	va_list argptr;

	va_start(argptr, fmt);
	if (developer.value != 0.0f)
	{
#ifdef _WIN32
		char Dest[4096];
		Q_vsnprintf(Dest, sizeof(Dest), fmt, argptr);

		OutputDebugStringA(Dest);
		if (con_debuglog)
			Con_DebugLog("qconsole.log", "%s", Dest);
#else
		vfprintf(stdout, fmt, argptr);
		fflush(stdout);
#endif // _WIN32
	}
	va_end(argptr);
}

#endif // defined(REHLDS_FIXES) and defined(REHLDS_FLIGHT_REC)
