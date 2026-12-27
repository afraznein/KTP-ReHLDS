# [ReHLDS](https://github.com/ReHLDS/ReHLDS) Changelog

**ReHLDS** is a result of reverse engineering of original `HLDS` (build `6152`/`6153`) using `DWARF` debug info embedded into linux version of `HLDS`, `engine_i486.so`.

Along with reverse engineering, a lot of defects and (potential) bugs were found and fixed.

---

## [Unreleased]

### Added

- **`sv_unlag_percmd` (new, default `0`): judge each shot at its own command's time, for an A/B.**
  A move packet can carry several commands (a client whose `cl_cmdrate` is under its framerate, or
  backups recovered after loss), and `SV_ParseMove` rewinds the other players once for all of them,
  to a time taken from the packet. An older command in the packet was generated earlier, by the
  sum of the `msec` of the commands after it, so its shot is judged against a world that much too
  new. With `1`, a command holding `IN_ATTACK` or `IN_ATTACK2` gets the rewind moved back by that
  sum; recovered backups count, `lastcmd` replays do not (no client frame is behind them). A
  command holding neither button keeps the packet's rewind, which is what it gets today, so a
  packet with nobody firing still costs one rewind, and a firing one at most one per command.
  Every move restores the true positions first. The shift is added to the latency
  before the 1.5 s cap and `sv_maxunlag`, so the shift cannot take a shot past `sv_maxunlag`; at
  the ceiling there is nothing left to shift. It composes with `sv_unlagpush`, `sv_unlagsamples`
  and `sv_unlag_estimator`. With `0` the packet takes one `SV_SetupMove` and one `SV_RestoreMove`
  with a shift of 0, as before.
  Telemetry: bit 7 of the `ktp_rewind_v1` flags is set while the cvar is on
  (`KTP_REWIND_PER_COMMAND`, in the engine's `ktp_rewind.h`; a consumer that masks the flags to 7
  bits does not see it), and `depth_ms` / `want_ms` include the shift. `rewind:` counts every
  rewind performed, so on an armed server `attempts` can exceed the packet count; the
  `maxunlag` and `shadow` counts are per rewind too, the interp counts stay per packet.

### Fixed

- **A client dropped while its own move packet is being processed no longer leaves the packet half
  finished.** `SV_RestoreMove` asked about the shooter, `sv_unlag` and `pfnAllowLagCompensation`
  again before restoring, so a change to any of them mid-packet left the other players at their
  rewound positions. It now restores whatever this packet moved. `SV_RunCmd` checks after each game
  callback whether the client is still there: if not, it ends the command with `pfnCmdEnd`, and the
  rest of the packet's commands do not run. Before, it went on to read the cleared
  `host_client->edict`. Found by reading; never observed on a server. A packet in which nothing is
  dropped or switched off runs the same commands against the same positions, with `sv_unlag_percmd`
  at `0` or `1`; the one difference is that `pfnAllowLagCompensation` is no longer called a second
  time at the restore.
- **A client dropped inside the movement step of its own command no longer crashes the server.**
  `PM_SV_PlaySound` passed `host_client->edict` to `SV_StartSound`, which reads it. A drop clears
  it, so if a hook on one movement sound dropped the client, the next sound in the same
  `pfnPM_Move` read a null edict. It now passes `sv_player`, the same edict for a client that is
  still connected. A drop from the `SV_AllowPhysent` hook, which `SV_AddLinksToPM` calls while it
  walks the linked entities, now ends that walk and the command: the walk could go on through the
  dropped player's dead link, and `pfnPM_Move` ran for a client who had gone. The walk ends in
  every area node, so the hook is not called again for that client. Found by reading; never observed on a server.
- **`SV_ParseMove` initialises the move command before use.**

## [KTP-ReHLDS `3.22.0.1156`] - 2026-12-15

Fielded as `3.22.0.1156-dev`, built from `b49578f`.

### Added

- **Per-shot frame gap, as the named plugin API `ktp_rewind_frame_v1`.** The rewind record now
  carries `realtime - oldrealtime` of the server frame running the packet, in microseconds, taken
  in `Host_FilterTime` before `host_frametime`'s 0.25 s clamp. `GetFrameGap(slot, &gap_us)` follows
  the `ktp_rewind_v1` rules: false unless the record is open and owned by `slot`. It is written on
  every `SV_SetupMove` exit, so an uncompensated shot has one too. New header
  `ktp_rewind_frame_api.h`, byte-mirrored into KTPAMXX; `ktp_rewind_v1` is unchanged.
- **`net:` gains `send_gap_p95=` and `send_gap_p99=`, in microseconds, appended last.** The gap
  between consecutive datagrams to one client, pooled over clients (proxies excluded), in 10 us
  bins rounded to the nearest; a gap of 81.91 ms or more lands in the last bin. A client's last send
  is forgotten at connect and while it is outside the entity-update path, so a map load is not a
  gap. A late frame delays the send, and the `ack_*`/`arr_*` gaps cannot separate that from the
  client's packet rate. Profiling-gated like the rest of `net:`.

### Fixed

- **Entities that span more than 48 BSP leaves no longer walk the world tree on every visibility
  check.** For such an entity `SV_LinkEdict` keeps only a `headnode`, and `SV_CheckVisibility` called
  `CM_HeadnodeVisible`, which walks every node under it per entity, per client, per update; when the
  entity is hidden it walks the whole subtree. On `dod_catania_a3` (109 such entities, one spanning
  5,420 leaves) SEND took about 1.06 ms a frame against 0.03-0.10 ms on other maps. The set of
  leaves under a node is fixed for a map, so each headnode now gets a bitmask of those leaves the
  first time it is tested, and the test is an AND with the PVS row. The answer is the walk's
  answer, including which leaf it reports first, so the entity's visible-leaf cache fills the same
  way and nothing changes in what is sent. Masks live in a side table keyed by node and are
  dropped at map spawn; `edict_t` and the extension ABI are unchanged. A tree the mask cannot
  mirror, or a table past 16 MB, keeps the walk. `ktp_headnode_mask 0` restores the stock walk,
  read on every call. Offline on catania's BSP the test went from 6.8 us to 10 ns per check.

- **A drop in the first 10 s of a live half is no longer filed as `prelive`, and a drop in the 15 s
  after a half is no longer filed under it.** A disconnect's `net_client` slice takes the label of
  the last `ktp_net_flush`, which at go-live is the `prelive` flush and after a half is that half's
  closing flush. New server command `ktp_net_label <match> <half>` sets the label without closing
  the open slice (`ktp_net_label - -` clears it); KTPCvarChecker sends it after both flushes. Without
  the plugin change nothing differs.
- **`appversion.h` is rewritten when only the commit changes.** `appversion.sh` and
  `appversion.bat` compared only the version string, which carries the commit count, so a build
  after an amend or on a sibling branch at the same count kept the previous commit's
  `APP_COMMIT_SHA`, commit link and date, and the boot banner printed that SHA. Both now compare the
  SHA too. `rehlds/version/test-appversion.sh` runs the script in a throwaway repo through clean,
  staged, untracked, amended, sibling-branch and shallow states, and the *Version script states*
  CI job runs it.
- **`build_proxy.sh --verify` checks libstdc++ symbol versions.** It checked glibc versions only, so
  a `proxy.so` built with a newer g++ passed and then failed to load on the data server with
  `GLIBCXX_... not found`. `PROXY_MAX_GLIBCXX` (default `3.4.32`, what the pinned image's g++ 13
  emits) is checked the same way.
- **`Con_Printf` hooks no longer run on the Steam thread.** `Con_Printf` ran the `m_Con_Printf`
  hookchain before any thread check, and the Steam thread reaches `Con_Printf` on a failed
  `sendto()`, so a plugin's `RH_Con_Printf` handler would have run there. Off the game thread it now
  calls `Con_Printf_internal` directly. No plugin registers the hook today. The cross-thread console
  gate (`.github/scripts/con_thread_safety.py`) reds a hookchain call that is not under
  `if (KTP_IsGameThread())`.
- **A failed `HPAK_CreatePak` no longer leaves a pak that breaks every later upload.** Its two
  out-of-memory bails closed the new file and returned, leaving an empty or header-only `.hpk`;
  every later `HPAK_AddLump` then opened it and failed. Both bails now unlink it.
- **A failed-rcon source that keeps failing slowly is still audited.** The per-source audit cap
  in `SV_RconFailureAuditAllowed` was a lifetime count on the failure-table entry, so a source
  failing below the ban rate (a tool still holding a rotated password, a slow guesser) was audited
  three times and then never again. It is now three audits per source per 60 s window. A count of
  throttled attempts used to wait for the next allowed audit, which such a source might never
  produce; `SV_KtpFlushSuppressedRconAudits` now prints it from the frame once a minute when no
  audit has carried it: `KTP: <n> failed rcon attempts were not audited (throttled) since the last
  audited one`, on the console and the L-log.
- **A repeated pause call no longer re-latches the silent-pause mode.** `SV_BroadcastPauseState`
  read `ktp_silent_pause` on every pause call, so a second `SetServerPause(true)` after the cvar
  flipped turned a loud episode silent and its unpause sent no `svc_setpause 0`. The mode is now
  latched only when an episode opens. A map change, a saved-game spawn and
  `IRehldsServerData::SetPaused` change the pause state without telling clients; they now close the
  episode and clear the spawn-notice flag, so a client joining a later pause is not told about one
  that already ended.
- **The rcon password no longer reaches the console or the logs, so `sv_rcon_condebug 1` is safe.**
  The `Rcon:` / `Bad Rcon:` line used to print the whole packet, `rcon <challenge> "<password>"
  <command>`, to the console, `qconsole.log`, the L-log and every `logaddress` (clear UDP). It now
  prints the packet with the password token replaced by `<rcon_password>`, parsed the way `SV_Rcon`
  parses it (quoted or not, any whitespace). The attempted password is replaced whether or not it
  was right; a non-numeric challenge is replaced too (a client that skips the challenge puts the
  password there); the value after any `rcon_password` in the command (`rcon_password <new>`,
  `amx_cvar rcon_password <new>`) is replaced up to the end of that command; and any remaining
  occurrence of the live password, even inside another word, is replaced. Output printed while an
  rcon command runs (for example a bare `rcon_password` query) has the live password replaced in
  the console copy only; the rcon sender's reply is unchanged.
  The default stays `sv_rcon_condebug 1`: with the redaction that default no longer leaks, and it
  puts the output of rcon-run commands (map-load warnings, plugin failures, refusals) back in
  `console.log`, which `0` removes. A server that set `0` to hide the password can go back to `1`
  once every instance runs this engine. The audit hook still receives the unredacted command, as
  before. Upstream code touched: the two log lines in `SV_Rcon` and the console echo in
  `Con_Printf_internal`.

## [KTP-ReHLDS `3.22.0.1128`] - 2026-12-01

Fielded as `3.22.0.1128-dev`, built from `4a924087f`.

### Fixed

- **A paused frame no longer sends to a client every frame while its reliable message is unacked.**
  `SV_SendClientMessages` forced a send during the temporary unpause whenever
  `netchan.message.cursize > 0` and reset `netchan.cleartime` to bypass the rate limit. But
  `Netchan_Transmit` moves the message out only once the previous reliable is acked, so for about
  one round trip after every chat line or pause-HUD announcement each client (the HLTV proxy
  included) got a datagram on every server frame with its `rate` ignored. Both arms are gone, so
  the send path is upstream's again: `next_messagetime` delivers chat during a pause within one
  update interval. Upstream code touched: the two KTP blocks in `SV_SendClientMessages` are removed.

- **`IRehldsServerData::IsPaused()` answers true inside a paused frame**, including in the
  `SV_UpdatePausedHUD` hook and the send path, where `g_psv.paused` is cleared for the body of
  the frame. It now reads `g_psv.paused || g_ktp_temporary_unpause` (`SV_KtpIsPaused`).
  **`SetPaused()` now clears the temporary-unpause flag** the way `SetServerPause` does, so a
  `SetPaused(false)` made during a paused frame is no longer undone at frame end. Nothing calls
  either today.

- **A retouch raised during the physics entity loop is applied again.** `SV_Physics` hoisted
  `gGlobalVariables.force_retouch` into a local before the loop, so a think that enabled a trigger
  (`force_retouch++`) relinked nothing for the rest of the loop, and the counter was then
  decremented to 0, losing the retouch. The global is read per entity again, as upstream does.

- **The `+m` dirty marker catches staged and new files.** `appversion.sh` and `appversion.bat`
  used `git ls-files -m`, which sees only working-tree edits against the index, so a build with
  `git add`ed or new files was stamped as the clean commit. Both now use
  `git status --porcelain --untracked-files=normal` (with `--no-optional-locks`, so the version
  step never takes the index lock).

### Added

- **The boot banner prints the commit.** `Version: <APP_VERSION> (<date>) commit <sha>`, so
  `console.log` records which commit started next to the md5 check.

- **A client that spawns during a pause is told the server is paused, if the others were.**
  `SV_WriteSpawn` writes `svc_setpause 1` into the spawning client's signon when the server is
  paused and the last pause notice actually sent to clients was a pause
  (`SV_KtpSpawnNeedsPauseNotice`). Under `ktp_silent_pause` nothing is sent, so a silent pause
  stays silent for a late joiner too. Upstream left this as a TODO in `Host_TogglePause_f`.

- **Failed-rcon audits dropped by the throttle are counted.** `SV_RconFailureAuditAllowed`
  counts every refusal (global 1/s cap and per-IP cap) and hands the count to the next audit
  that is allowed, which prints it on the console and the L-log just before the audit hook fires:

  ```
  KTP: 7 failed rcon attempts were not audited (throttled) before this one
  ```

  The line is printed before the packet redirect, so it never reaches the prober. HLStatsX
  ignores it (no parser matches a line starting `KTP:`).

- **Each loaded extension's md5 is printed at boot**, after `Extension loaded:`, the way the game
  DLL's is: `KTP-REHLDS: extension md5 <hex>, <path>` (`unreadable` if the file cannot be read
  back). It reuses the door guard's stdio hash.

  `ktp_pause_rcon_tests.cpp` covers `IsPaused`/`SetPaused` across the paused frame, the spawn
  notice for a loud pause, a silent pause, a mid-episode cvar flip and an unpause, and the
  suppressed-audit count across two sources and its reset.

### Documentation

- Comments in `sv_main.cpp` and `mem.cpp` name functions instead of line numbers; the
  `Host_FilterTime` tolerance comment states the property instead of wrong arithmetic; the
  `-absgrid` loop comment says the loop does run back to back after an overrun (cheap, because
  `Host_FilterTime` rejects those iterations).

## [KTP-ReHLDS `3.22.0.1126`] - 2026-11-22

Fielded as `3.22.0.1126-dev`, built from `5ca4a99f7`.

### Added

- **A reversal guard for blocked rotating doors, behind `ktp_door_reversal_guard` (default `0`,
  off).** A door closing onto a player it cannot push clear is blocked, and DoD's
  `CBaseDoor::Blocked` calls `DoorGoUp`, which picks the side to reopen toward from the facing
  of whoever last opened the door. For about half of all facings that side lies past the
  blocker, so the door keeps pressing into him. `Blocked` acts at most once per 0.25 s of server
  time, so the door alternates there until the opener turns or the blocker leaves: the long
  holds in `push:` (seconds of `blocked_ms` per interval on door maps, unchanged by
  `ktp_pusher_step_hz`). The reproduction and the reasoning are in
  `design/rotating-door-holds/README.md` (#71).

  With the cvar armed, `SV_PushRotate` notes the door's `avelocity` and `nextthink` before
  `pfnBlocked` and looks again after it. If the game re-targeted the door and it still turns the
  way the blocked step did, the guard re-targets it to the other of `DoorGoUp`'s two
  destinations (`-final`), at the game's speed, writing `avelocity`, `nextthink` and the game's
  private `m_vecFinalAngle` together, since `AngularMoveDone` snaps the door to that field. A
  call the game's 0.25 s limiter swallowed changes nothing and the guard does nothing; a door the
  game turned back by itself is left alone. `-final` is the side the door came from only for a
  door that rests closed at 0, so the guard also reads the game's `m_vecAngle1` (`0x1a8`) and
  leaves any other door alone; a re-target to closed then mirrors onto itself and is left alone
  too. A door with a `targetname` is left alone, because `Blocked` moves every door sharing it and
  turning back one leaf would split the pair.

  Two checks bound the write into game private data. The game DLL's md5 is taken when it loads
  (one line on the console, `game DLL md5 ...`), and the guard runs only on
  `4f4727b2390d3a0ed6f5ad862dd6d4be`, the `dod_i386.so` the field offset (`0x1e8`) was read
  from; armed on any other build it logs `door_guard: refused` and sets the cvar back to `0`.
  Before each write the field must equal `angles + avelocity * (nextthink - ltime)` within
  float rounding of `nextthink`, or the guard writes nothing. Only `func_door_rotating` is
  touched.

  `push:` gains two fields, appended at the end: `guard=` counts re-targets made, and
  `guard_skip=` counts re-targets refused because the field failed its self-check. Both are 0
  with the cvar off.

  Upstream code touched, as insertions only: `SV_PushRotate`'s block path (two snapshots before
  `pfnBlocked`, the guard call after it) and `LoadEntityDLLs` (the hash after `LoadThisDll`).

  ```
  [KTP_PROFILE] push: blocked=3 rotate=3 move=0 episodes=1 pushers=1 untracked=0 client_blocks=3 victims=1 blocked_ms=6.3 guard=1 guard_skip=0
  ```

  `ktp_doorguard_tests.cpp` covers the thunder2 wedge (-43 degrees, sent on to +90, comes back to
  -90 at 100 deg/s in 0.47 s), the other swing side, every case left to the game (limiter, game
  reversal, opening door, a close with no mirror, a door closed at 90), a field that does not
  match (zeroed, half a degree off, the other side, wrong pitch, garbage, NaN, no move in
  progress), the self-check holding at map clocks up to two hours and 300 deg/s while still
  refusing half a degree, the identity pin to one bit, and the file hash.

- **Under Metamod, the door reversal guard checks the game DLL Metamod loaded, not Metamod.**
  The identity pin hashed whatever `liblist.gam`'s `gamedll_linux` names. In Lane B's bot topology
  that is `metamod_i386.so` (md5 `c566a7aeac2e7ba76c6e631f235f9e13`), and the real game DLL comes in
  only through `+localinfo mm_gamedll dlls/dod_i386.so`, so the guard reported unavailable in
  every Lane B run with a bot. When the liblist file does not match the pin, `mm_gamedll` is set,
  and the loaded module exports `metamod_startup` (Metamod's own startup, which is what loads
  `mm_gamedll`), the engine resolves `mm_gamedll` the way Metamod does: `<gamedir>/<value>` first,
  then the value as written, an absolute value as is. A candidate counts only if the dynamic
  linker already has that file mapped (`dlopen` with `RTLD_NOLOAD`, then the link map's file and
  the candidate are the same inode). That is a path-level check made once at boot; the file is
  then hashed by path, and its md5 goes through the same pin (`KTP_DoorGuardChooseIdentity`);
  nothing else can arm the guard. One extra console line names both files:

  ```
  KTP-REHLDS: game DLL /opt/hlds/dod/addons/metamod/metamod_i386.so (md5 c566a7aeac2e7ba76c6e631f235f9e13) is Metamod; hashing its mm_gamedll "dlls/dod_i386.so", loaded from /opt/hlds/dod/dlls/dod_i386.so
  KTP-REHLDS: game DLL md5 4f4727b2390d3a0ed6f5ad862dd6d4be, ktp_door_reversal_guard available
  ```

  If `mm_gamedll` names nothing mapped, or the mapped file cannot be read, it says which and keeps
  Metamod's md5, so the guard stays unavailable. The fleet loads no Metamod: its liblist file
  matches the pin and none of this runs. Windows builds keep the old behaviour.
  `ktp_doorguard_tests.cpp` covers the candidate order, the mapped-file check (libc as the mapped
  file, a scratch file as the unmapped one), the Metamod marker against a fixture `.so` the
  Unittests build makes (`ktp_metamod_marker`), and the identity decision: a mapped target that
  is not the pinned build stays unavailable, a pinned liblist file never consults the target, and
  an unresolved target keeps Metamod's md5.

## [KTP-ReHLDS `3.22.0.1116`] - 2026-11-14

Fielded as `3.22.0.1116-dev`, built from `2b5fd92bb`.

### Added

- **`push:` episodes mean something again under `ktp_pusher_step_hz`, and a new `blocked_ms=`
  field reads the same at any step rate.** An episode was a run of blocks on the same or the
  next frame. A stepped door moves only once per step, so a door held shut blocks once a step,
  two or three ~1 ms frames apart at 500 Hz, and every one of those blocks opened a new episode:
  on the fleet `episodes=` came out equal to `blocked=` in every interval. With stepping armed a
  block now also continues the run when it lands within one step period plus the current frame
  of the last one (`KTP_PushEpisodeGap`), the widest spacing two consecutive steps can have. At
  `ktp_pusher_step_hz 0` the gap is 0 and the frame rule runs unchanged, so a per-frame baseline
  stays comparable.

  `blocked=` counts pusher moves, so its unit changes with the cvar: a frame at 0, a step above
  it. `blocked_ms=` sums the `movetime` of each blocked push, once per pusher per frame, so it is
  the door motion lost to blocks in milliseconds whatever the step rate. Appended at the end of
  the line; nothing in the stack parses `push:` positionally.

  ```
  [KTP_PROFILE] push: blocked=500 rotate=500 move=0 episodes=1 pushers=1 untracked=0 client_blocks=500 victims=1 blocked_ms=1000.0
  ```

  `ktp_pushtelemetry_tests.cpp` holds a door shut for a second at 500 Hz on alternating 0.9/1.1 ms
  frames (one episode, one second of blocked time), the same hold under the frame rule (one
  episode per step, the fleet's reading), a swing-back half a second later (a second episode),
  both edges of the gap, and a rotate+move frame counted once.

## [KTP-ReHLDS `3.22.0.1110`] - 2026-11-10

Fielded as `3.22.0.1110-dev`, built from `3afce0d6c`.

### Added

- **Fixed-rate pusher stepping, behind `ktp_pusher_step_hz` (default `0`, off).**
  Doors advance by `host_frametime` every server frame, so on a ~1 ms frame they move
  in 0.1° slivers, and a door that is blocked reverses by one sliver per frame — a
  shallow overlap that a single legacy 10 ms reversal cleared becomes a per-frame
  block/reverse fight. With the cvar armed, `SV_Physics_Pusher` banks frame time per
  pusher and pushes only once `1/hz` seconds have accumulated, passing the banked time
  as `movetime`; at `100` every door steps exactly as it did on a 100 fps server.
  Player movement, traces, hit registration, lag compensation and client updates are
  untouched.

  A think that falls inside the banked time lands on `thinktime` and drops the rest,
  the same remainder upstream drops, so a swing takes the same time and fires its think
  on the same frame. The bank is keyed on edict slot, `serialnumber` and `spawncount`
  and is cleared whenever the cvar reads `0`. At `0` the upstream movetime selection
  runs unchanged. `ktp_pusherstep_tests.cpp` pins the off path against upstream's
  expression, ten 1 ms frames making one 10 ms step, no time lost or doubled across
  100,000 frames of the fleet's 0.98 ms frame, the think landing, and a 90° swing at
  1 ms frames finishing on the same angle in under a hundred pushes.

  Arming it changes what the `push:` record counts. Freeze a baseline first.

### Fixed

- **A `net_client:` slice with no packets is printed instead of skipped, so a client that
  stops sending leaves rows rather than a hole.** `KTP_NetClientEmitOne` required
  `c->packets`, and a client that is timing out sends none. Its 10 s slices were therefore
  dropped for the whole stall, and so was the `end=disconnect` slice when the timeout
  finally dropped it, which is the slice the disconnect path was added to keep. In
  `ktp_net_clients` this showed up as one player's rows stopping for 30 to 121 s inside a
  half and resuming with nothing marking the gap. The engine's own client count dipped
  by one across each of those holes.

  The decision is now `KTP_NetClientSliceWanted`: connected, not a proxy, not a bot.
  An empty slice prints `pkts=0` with zero percentiles (`KTP_HistPercentile` returns 0 on
  an empty histogram), `pps=0.0` and `cmds_pkt=0.00`. Consumers that average a field across
  a player's slices will now see those zeros, where before they saw no row at all.

## [KTP-ReHLDS `3.22.0.1103`] - 2026-11-08

Fielded as `3.22.0.1103-dev`, built from `4c73a83d9`.

### Added

- **`appversion.sh` refuses the build when it cannot determine its own commit.** Every git
  call in it had a silent fallback, so a build with no readable history wrote
  `APP_VERSION "3.22.0.0-dev"` with an empty `APP_COMMIT_SHA`, `make` returned 0, and
  `build_linux.sh` printed `BUILD COMPLETE!` and `[KTP-BUILD] OK` over it. The engine was
  functionally correct and provenance-blind, and because identity here is the md5 and never
  the banner, every identity check passed it — the only tell was a **zero build number**,
  caught by reading `3.22.0.0-dev` against a fielded `3.22.0.1076-dev`.

  `check_git_provenance()` probes `rev-parse --verify HEAD` and `rev-list --count HEAD` and
  exits 1 when either comes back empty or the count is `0`, which fails the `appversion`
  CMake target before anything is compiled. It prints git's own stderr, because that is the
  only place the cause is visible.

  `REHLDS_ALLOW_NO_GIT=1` is the deliberate escape for a build outside any checkout (source
  tarball, vendored copy). It prints the entire refusal anyway and stamps
  `APP_VERSION "3.22.0.0-nogit"` with `APP_COMMIT_SHA "nogit"`, so the artifact says what it
  is instead of carrying a number that reads like a real one.

  ⚠️ The condition that found this — a Windows git worktree built through WSL, whose `.git` is a
  **file** holding a Windows gitdir path that git inside WSL reads as relative — is documented
  in `CLAUDE.md` § Build provenance. The doubled path in the resulting `fatal:` is the diagnosis.

- **The provenance gate now rejects a shallow clone, and covers the MSVC path.** That gate shipped
  with two holes named in its own PR rather than left to be found; these are both of them.

  `git rev-list --count` answers **1** in a `--depth=1` clone instead of failing, so a gate that
  rejected only `0` let it through and stamped `3.22.0.1-dev` -- measured against the `3.22.0.1097-dev`
  the same tree reports with its history intact. A build number that is wrong but plausible is worse
  than a zero, because the zero was the only tell anyone had. `check_git_provenance()` now also reads
  `rev-parse --is-shallow-repository` and requires a count above 1, and the refusal names
  `git fetch --unshallow` / `fetch-depth: 0` as the remedy. That probe is blank on git before 2.15,
  where the count floor still catches `--depth=1`.

  No job in this repo was affected: everything that reaches the version step -- `windows` and `linux`
  in `build.yml`, `engine-unittests` and `build-linux` in `ktp-ci.yml` -- already sets `fetch-depth: 0`.
  The four checkouts that do not are in `header-drift` and `console-thread-safety`, and neither job runs
  cmake, `build.sh` or msbuild. The hole was latent here and live for anyone cloning, which is why it is
  closed in the gate and not by editing workflows.

  `appversion.bat` still carried the original silent fallbacks, and
  `rehlds/version/msvc/version.vcxproj` calls it on every `ReHLDS.sln` build. It now refuses on the same
  three conditions, with the same wording and the same `REHLDS_ALLOW_NO_GIT=1` escape.

## [KTP-ReHLDS `3.22.0.1094`] - 2026-11-04

Fielded as `3.22.0.1094-dev`, built from `f2005440c`.

### Added

- **A report-only containment probe for pushers, behind `ktp_pusher_contain_report`.**
  A blocked push is already counted — `pfnBlocked` fires, the engine reverts both
  parties and the `push:` record gets a row. The stuck-in-a-door reports describe the
  other case: the door finishes its swing, parks, and a player is inside it with
  nothing logged anywhere. The block path cannot see that case, because it only runs
  for contacts the hull test already selected and pushed.

  `ktp_pusher_contain_report 1` samples the stopping edge instead. `SV_Physics_Pusher`
  notes whether the entity was moving on entry; if the think then parks it, each
  connected client's hull is clipped against that pusher alone with
  `SV_ClipMoveToEntity`, and a `startsolid` is a containment. Nothing moves and no
  engine state changes — `SV_ClipMoveToEntity` takes its trace by value, so unlike
  `SV_TestEntityPosition` it does not overwrite the global trace the game DLL reads.

  New `[KTP_PROFILE] contain:` record, emitted every interval:

  ```
  contain: armed=1 stops=42 tests=168 hits=2 unblocked=2 blind=0 clients=1
  contain_detail: pusher_last=57(func_door_rotating/door_a) victim_worst=3(name) victim_worst_n=2
  ```

  `armed=` and `stops=` are why a zero here is readable. The record prints whether the
  cvar is on at all, and `stops=` counts the pushers that reached the stopping edge, so
  `hits=0` can be told apart from a probe nobody armed and from an interval in which no
  door stopped. `unblocked=` is the subset with no block on record for that pusher this
  interval — the population a nudge inside the push path could never reach, since a
  blocked push reverts. `blind=` counts `unblocked` hits taken after the 16-entry
  tracking table had already overflowed, where "no block on record" may be the table
  rather than the engine.

  What it settles: whether the reported symptom is a containment the hull test missed
  at all. Until it reports a non-zero `unblocked`, a nudge of any magnitude inside
  `SV_PushRotate` is a fix for a population that has not been shown to exist.

  A blocked pusher reverses rather than parking, so the two records are close to
  disjoint by construction. Costs one global float compare per `MOVETYPE_PUSH` entity
  per frame while disabled, and one hull trace per connected client per door stop while
  armed. Requires `ktp_profile_frame 1`, like the rest of the push telemetry — the
  interval record is the only reader.

  `FCVAR_SERVER`, deliberately, and it is the only flag here with an effect: in a `SWDS`
  build `FCVAR_ARCHIVE` reaches only `Cvar_WriteVariables`, whose sole caller
  `Host_WriteConfiguration` is compiled out by `#ifndef SWDS` and returns on
  `ca_dedicated` besides, and `FCVAR_SPONLY` is tested against `g_pcls.state` on the
  client. `FCVAR_SERVER` is what puts the arm state in the match log twice over —
  `Log_PrintServerVars` at every log open, and `Cvar_DirectSet` on each change — which
  for a measurement whose entire output is log lines is the difference between a clean
  result and a probe that never ran. The cost is accepted: `Cvar_DirectSet` also
  broadcasts the change to connected players, and `FCVAR_UNLOGGED` would suppress the
  broadcast and the log line in the same branch, so the quiet option is also the blind one.

- **Two measurements of what LAN removes.** In 15 12-mans (78,334 shots) settings changed
  neither registration (99.97%) nor the rewind's reach. What separates an online match from a
  LAN is how stale the picture is on each side of a shot, and the engine recorded neither.
  - **`net_client:` gains `ack_p50/p95/p99`, `ack_max` and `ack_late`.** The time between the
    client acknowledging successive new server updates, measured on every packet. Arrivals
    already measure the upload. A steady arrival gap beside a long ack gap means updates
    stopped reaching the client, and for that long it drew everyone else from a stale
    snapshot. That is the stutter and teleporting a player sees. `ack_late` counts gaps of
    50 ms or more, the report's frame-hitch line. The fields are appended before `end=`,
    because `reason=` stays last.
  - **New named plugin API `ktp_rewind_shift_v1` (`ktp_rewind_shift_api.h`).**
    `GetTargetShift(shooter, target, &units)` returns how far the open rewind moved a target
    from its true origin (`truepositions[].neworg` vs `oldorg`). A consumer stamps it when a
    trace hits a player. It is the victim's "shot behind the wall", measured per hit. The API
    gets its own header and name, so the frozen `ktp_rewind_v1` layout is not edited. CI
    byte-diffs the KTPAMXX mirror the same way, warning (not failing) until KTPAMXX carries
    the file.

### Verified — a multi-second client stall is the norm, the flood kick is its consequence, and "Atlanta-only" is refuted

Two live player reports closed as negative findings on 2026-11-03. **Nothing in the engine
changes.** Both are recorded because the obvious next step for either is a measurement that cannot
be made; the durable halves are in `CLAUDE.md`.

**Stalls are the ordinary case, not the symptom.** Across **1,050** per-client disconnect summaries
from non-kicked clients on the same hosts, the p95 of each client's worst move-packet gap ran
**2.9-3.8 s** by host while the servers held **~999 fps**. A reported 1-2 s freeze is inside that
distribution, and the server was not behind during it.

**The single flood kick in the retained window pairs with one of those summaries, and the pairing is
what settles the direction.** Atlanta 27015, 2026-11-01 15:09:10: an ordinary client at ~91 packets
a second and exactly one command per packet, an **18,765 ms** longest move-packet gap, kicked when
the packet that ended the gap arrived. ✅ **Control: the worst gap among all 1,050 non-kicked
summaries was 14,475 ms** — the kicked client's gap exceeds every one of them, so a long gap is not
a property the kicked and the un-kicked share. ✅ `gap_max_ms` caps at 65,535 ms, so neither figure
is a saturation.

🔑 **The direction comes from the code rather than the correlation.** `SV_ParseMove` hands the
limiter `numcmds + net_drop` and `net_drop` is the sequence gap, so the stall is itself the thing
that exceeds the ceiling. The freeze is primary and the kick is downstream of it. There is no flood,
and no queue of commands anywhere to look for.

⛔ **Both `*_punish` values reading `-1` is a config property, not an engine default.** All four
default to `5` minutes in `rehlds_security.cpp`, where `< 0` selects the kick branch and `>= 0`
auto-bans; the `-1` comes from `dodserver.cfg`. Since `3.22.0.930` the ban branch is no longer a
silent no-op, so that is a live prerequisite rather than a historical note.

⛔ **Two measurements that look available and are not.** The limiter's measured rate is printed only
by `Con_DPrintf`, which needs `developer != 0`, and `developer` is `0` on all 24 — the log keeps the
drop reason and not the rate. And console retention floors at **2026-10-13** fleet-wide, so the
reported 2026-09-12/13 onset window cannot be read, now or later.

**"Atlanta-only" is refuted for the second time, and on a different window than the first.**
Timeouts as a share of all client drops over 2026-10-13 to 2026-11-03: Dallas **7.47%**, Atlanta
**5.51%**, Chicago **5.45%**, New York **4.69%**, Denver **2.99%**; Atlanta against the rest of the
fleet **4.84%**, and the lowest of the three busy regions on overflow per session. ⚠️ A raw timeout
count tracks how much a region is played and will always name the busiest one, which is the shape
the original claim had. A separately root-caused crash in the same period — a map distributed
without its models — does not cover the reporter's dates and is not its explanation.

### Documentation — four facts the pusher work paid for that only the PR bodies held

**Nothing in the engine changes.** All four were measured while building
`ktp_pusher_clock_quantize` and `ktp_pusher_contain_report`; each one is a conclusion a later reader
of this code would get wrong by default, and each lived only in a PR body or a merged diff. The
durable halves are now in `CLAUDE.md`.

**`FCVAR_ARCHIVE` cannot persist a cvar in this binary, and reaching for it is the obvious move.**
It is read in exactly one place — `Cvar_WriteVariables`, which is `NOXREF` — and both callers are
inside `#ifndef SWDS`, the second also returning early on `g_pcls.state == ca_dedicated`, while
`SWDS` is a compile definition of the engine target. Setting it advertises persistence that does not
exist. `FCVAR_SERVER` is the only flag with a live effect here; persistence is `dodserver.cfg`,
because a `changelevel` re-execs it and discards an rcon set.

**`KTP_PusherClockStep` has no floor on purpose, and adding the obvious one is a regression.** One
return value is both the clock advance and the push distance, so no single number serves both: at
the threshold one ulp of the clock is `0.00390625 s` against a `0.001 s` frame, so a floor at one ulp
would run the clock and the push nearly four times fast, in the exact regime the quantize protects.
Handing back the raw `movetime` degrades to upstream behaviour instead, which for a cvar-gated change
is the safe direction. The branch needs one entity's own clock past `2^15 s` at 1000 fps, and that
clock advances only while its entity moves or waits and resets at every map load.

**A linear pusher repays clock drift with a traced move and a rotating one does not.** The SDK's
`CBaseToggle::LinearMoveDone` measures the residual and, above `0.03125` — the same 1/32 unit as
`DIST_EPSILON` — re-issues the move, which runs back through the pusher and therefore traces, pushes
and can block; `AngularMoveDone` assigns `m_vecFinalAngle` and returns. So the clock bug applies to
every `MOVETYPE_PUSH` entity while its visible consequence is structurally confined to rotating
ones — an independent reason for the same locus the map content already pointed at. No patch is
available on this leg: `KTPhlsdk` is what modules are built against, not the source of the shipped
game library.

**This repo mixes line endings within itself.** `rehlds/engine/sv_phys.cpp` and `sv_phys.h` are CRLF
throughout; `sv_main.cpp`, `ktp_pushtelemetry.h`, this file and `CLAUDE.md` are LF. An
LF-normalising write to either `sv_phys` file rewrites every line and buries the change it was
making — which is a live hazard, since the pusher work lives in exactly those two files.

### Fixed

- **The command-rate average check reads the *burst* cvar to decide whether it is
  switched off, so neither `max_avg` cvar can disable the check it names and either
  `max_burst` cvar silently disables two checks instead of one.**
  `CMoveCommandRateLimiter::CheckAverageRate` and
  `CStringCommandsRateLimiter::CheckAverageRate` both guarded on
  `..._max_burst.value <= 0.0f` while comparing against `..._max_avg.value`. The
  burst halves guard on their own cvar, so `<= 0` disabling a check is the
  established convention here; the average halves were reading the wrong one.

  Both directions matter and both are reachable from a plain config edit. Setting
  `sv_rehlds_movecmdrate_max_avg 0` to switch the average limiter off left it armed
  and comparing every client's rate against zero, so each active client exceeded the
  limit at the next half-second tick and was kicked or auto-banned — the whole server
  emptied. Setting `sv_rehlds_movecmdrate_max_burst 0` to drop only the burst check
  also disarmed the average one, leaving no command-rate protection while the average
  cvar still read as a live limit. The string-command limiter had the same pair.

  Each guard now reads the cvar whose threshold the function enforces. No behaviour
  changes while both cvars are positive, which is every configuration that was not
  already hitting one of the two faults.

- **A pusher's own clock ticks at a different rate than its push moves, so a door
  arrives at its think time off the angle that was planned.** `pev->ltime` is a float
  that runs for as long as the entity keeps moving or waiting, and `SV_PushMove` /
  `SV_PushRotate` advance it with `ltime += movetime` while deriving the push itself
  from the unrounded `movetime`. Past a few hundred seconds the clock cannot hold
  `ltime + movetime`, and because every step is the same size the loss is not noise —
  the clock advances by `round(movetime / ulp) * ulp` every frame, a fixed ratio. The
  game DLL's `AngularMoveDone` then assigns the final angle directly, without pushing
  anyone, so whatever the swing overshot or undershot is given back as a jump that
  moves no player.

  `ktp_pusher_clock_quantize 1` quantizes `movetime` to what the clock can represent
  at its current magnitude before either push call, so the push distance and the clock
  advance agree. Default `0`; the `0` path is byte-for-byte the previous one.

  The size is set by where `movetime` falls on the clock's resolution, which is why
  this is a high-frame-rate problem. Simulating the engine's own loop for a 90 degree
  swing of a 100 deg/s door — every `func_door_rotating` in the live rotation — a 1 ms
  frame ends **+2.16 degrees** past the planned angle at a clock of 513 s and **-0.63
  degrees** short of it at 400 s; the sign flips at 512 s because `0.001 / ulp` rounds
  down above the boundary and up below it. A 10 ms frame at the same clocks stays
  inside 0.09 degrees, and the quantized path inside 0.01 degrees at both rates.

  ⚠️ **The two-line form of this fix compiles to nothing here.** `float newl = ltime +
  movetime; movetime = newl - ltime;` returns `movetime` unchanged at `-O2` and above,
  because the engine is 32-bit with GCC's default `-mfpmath=387`: the sum stays in an
  80-bit x87 register and the rounding being measured never happens. Measured against
  `-mfpmath=sse`, which quantizes at every level. The `volatile` store in
  `KTP_PusherClockStep` is the mechanism, not a style choice — removing it changes the
  shipped `engine_i486.so` md5 and reds the swing test eight times.

  Blocked pushes were checked: both `SV_PushMove` and `SV_PushRotate` undo with
  `ltime -= movetime` on the same parameter they were handed, so a blocked door backs
  the quantized amount out and lands on exactly the clock it started from. The
  shortened final step, `thinktime - ltime`, is already representable and comes back
  from the quantizer unchanged, so the clock still lands exactly on `thinktime`.
  `SV_Physics_Pusher` is the only caller of either push function, so one call site
  covers sliding and rotating pushers both.

  Applies to every `MOVETYPE_PUSH` entity, not only doors. Untested on a live
  1000-fps server: `ktp_pusherclock_tests.cpp` pins the arithmetic and a simulation of
  the physics loop, which is not the same as watching a door.

  **No floor on `movetime`, and that is the decision rather than an omission.** When the
  step quantizes to zero the function hands back the raw `movetime`, which is the
  unfixed upstream path — the guarded build degrades to the engine's own behaviour
  instead of preventing both branches. A floor cannot be expressed here: the one return
  value is both the clock advance and the push distance, and the branch exists precisely
  where no single number serves both. Flooring to one ulp of the clock at the threshold
  would advance `ltime` by 0.00390625 s for a 0.001 s frame — a clock running 3.9x fast
  and a push 3.9x too long, a new defect in exactly the regime the fix protects. Making
  both branches unreachable means separating the two quantities through `SV_PushMove`,
  `SV_PushRotate` and `SV_Physics_Pusher`, which changes the physics rather than the
  clock bookkeeping.

  The branch is also unreachable on this fleet. `step` vanishes when `movetime` falls
  below half the clock's resolution, so at 1000 fps it needs `ltime` at 32768 s and at
  100 fps at 262144 s — 9.1 hours and 3 days of one entity's own clock, which resets at
  every map load. Degrading to upstream is the safe direction for a cvar-gated change:
  the guarded path cannot be worse than the unguarded engine, so arming the cvar
  introduces no failure mode of its own.

## [KTP-ReHLDS `3.22.0.1076`] - 2026-10-30

Fielded as `3.22.0.1076-dev`, built from `4fedf6454`.

No entry of its own. Code changes: `git log feb155bcc..4fedf6454`.

## [KTP-ReHLDS `3.22.0.1073`] - 2026-10-25

Fielded as `3.22.0.1073-dev`, built from `feb155bcc` (the main commit at that build number; the base
was not recorded).

No entry of its own. Code changes: `git log 9a3113e7b..feb155bcc`.

## [KTP-ReHLDS `3.22.0.1071`] - 2026-10-24

Fielded as `3.22.0.1071-dev`, built from `9a3113e7b`.

No entry of its own. Code changes: `git log 44f859f4d..9a3113e7b`.

## [KTP-ReHLDS `3.22.0.1069`] - 2026-10-19

Fielded as `3.22.0.1069-dev`, built from `44f859f4d`.

No entry of its own. Code changes: `git log 9c61f2ae5..44f859f4d`.

## [KTP-ReHLDS `3.22.0.1065`] - 2026-10-13

Fielded as `3.22.0.1065-dev`, built from `9c61f2ae5`.

### Added

- **`Proxy::FlushDemoBuffer` now says which of its no-write paths it took.** The flush has
  written **zero** frames to every demo the patched proxy has produced since it was deployed,
  on both halves of every match. Measured by differencing each frame's embedded `svc_time`
  against its own `demo_time`: the live write path writes the delay once and the flush writes
  it twice, so the two separate inside the file with no log reading. That offset is flat at the
  delay from the first frame to the last on every demo examined, which is what a file with no
  flushed tail looks like, and `nFrames / fTrackTime` across the archive sits in one band with
  no demo approaching the rate a recovered minute would produce.

  **Five** paths write nothing and the demo file cannot tell them apart: the delay/inactive
  guard, the null-frame guard, a seqnr span that leaves the loop body unreachable,
  `DemoClient::WriteDatagram` returning on `deltaFrameSeqNr == frame->seqnr`, and -- the one a
  first pass misses -- the demo file never having opened at all. `WriteDatagram` discards
  `StartRecording`'s return, sets `m_LastFrameSeqNr` *before* the overflow checks and the
  write, and `DemoFile::WriteDemoMessage` returns silently on an invalid handle, so the frame
  counter can march the whole span with nothing on disk. The counter proves the call RAN, not
  that bytes landed, which is why the line also reports the demo file's own recording state and
  name.

  Measurement rules out a zero delay (it would put the demo's offset near zero rather than at
  the delay) and an inactive demo client (the file is still open, since `Completed demo` comes
  from world signal 2 and this runs on signal 1). The early-return leg is also narrower than it
  looks: `m_LastFrameSeqNr` changes nowhere else, so at most the FIRST present frame can take
  it -- a wide span with `absent < span` excludes that hypothesis outright.

  Known residual, deliberately not chased here: if the unreliable stream overflowed it is
  cleared before the write, so the written length can reduce to zero with the counter advanced.
  And a mid-loop `Disconnect` on reliable overflow resets the counter and starts a second
  timestamped `.dem`, which this line would read as a clean flush -- pre-existing behaviour,
  named rather than changed.

  `Printf` rather than `DPrintf` deliberately: a `DPrintf` is invisible at `developer 0`, so it
  would make the next measurement a clean zero either way. One line per level change is the
  whole cost, which is why this is observability to keep rather than a patch to revert.
  `DemoClient` gains a const accessor for its frame counter -- the only change to an upstream
  file, one line, no behaviour.

  Reading it: world signal 1 has two emitters, and `World::NewGame` runs on every serverinfo
  packet rather than only a map change, so a proxy that is not recording logs the
  `not attempted ... inactive` line at every connect -- that is the idle norm, not a fault. A
  relay proxy reports `delay 0.0` by construction, since `GetDelay()` returns 0 when it is not
  master. And these ride the proxy's stdout, so read the unit journal WITHOUT a priority
  filter or the measurement comes back a clean zero.

  This changes nothing about what the flush writes, so a demo recorded with this build is still
  short by the tail. `proxy.so` is not on the `stage-wave.py` fleet path: it is one binary
  shared by all 24 HLTV instances on the data server, must be built by `build_proxy.sh` against
  the target's own glibc, and is delivered by hand per the coordination repo's `NEIN-DEPLOY.md`.
  Reading the answer costs one HLTV restart.

- **`ktp_rewind_v1` — the rewind lag compensation set up for the packet being run, as a named
  plugin API.** Engine side of schema 26 (design: KTPInfrastructure
  `docs/handover/SCHEMA_26_SHOT_HITGROUP_AND_REWIND.md`). Until now nothing recorded the rewind
  per shot: the `rewind:` and `net:` lines are 10 s aggregates behind profiling, and they cannot
  say how many shots a different `sv_maxunlag` would have served.

  - `SV_SetupMove` writes one current-rewind record on **every** exit (the not-attempted gates,
    `SV_UPDATE_BACKUP <= 0`, the history miss, and a completed rewind): owner slot, the packet's
    `incoming_sequence`, flags, depth and want. `SV_RestoreMove` closes it before any of its
    exits. Every usercmd in the packet runs between the two, so a consumer reading it from a
    cmd's PreThink reads the rewind that cmd's traces ran against, replayed cmds included.
    A fakeclient never reaches `SV_SetupMove`, so a bot always finds the record closed or
    owned by another slot.
  - Flags: bit0 attempted, bit1 reached (the history reached the target time), bit2 clamped
    (pre-clamp latency `>= sv_maxunlag`, the engine's own comparison), bit3 hardcap (raw
    latency over the fixed 1.5 s cap, so want is a floor), bit4 pushed (target clamped to
    `realtime`), bit5 `sv_unlag_estimator` on, bit6 interp capped or floored. `depth_ms` is
    `realtime - targettime` after the clamp; `want_ms` is the same arithmetic on the pre-clamp
    latency, so it equals depth unless bit2 is set.
  - The write is unconditional, not behind `g_ktp_profiling_enabled`: a handful of stores per
    packet on values the function already computes. No rewind arithmetic changes.
  - Exposed through `Rehlds_RegisterPluginApi("ktp_rewind_v1", ...)`, registered in
    `LoadExtensionDLLs` before any extension loads. The struct is in a NEW header,
    `rehlds/public/rehlds/ktp_rewind_api.h`: a leading `size` and one function,
    `GetCurrent(slot, out)`, false unless the record is open and owned by `slot`.
    **`rehlds_api.h` is not touched** — no vtable slot, no `RehldsFuncs_t` entry, no
    `REHLDS_API_VERSION_MINOR` bump — so engine and KTPAMXX deploy in either order and a
    module on an older engine reads NULL. A layout change is `ktp_rewind_v2`, never an edit.
  - `KtpRewind` unit tests: every exit writes the record, restore closes it on both paths,
    `GetCurrent` refuses a closed record and a foreign slot, each bit matches the input that
    sets it, and want equals depth whenever bit2 is clear. KTP CI byte-diffs the header
    against KTPAMXX's `public/resdk/engine/ktp_rewind_api.h` once KTPAMXX carries it.

### Fixed

- **`Con_DebugLog` was an unsynchronized write reachable from the Steam background
  thread on every failed `sendto()`, 34 lines below the comment forbidding exactly
  that.** `sv_steam3.cpp`'s send loop calls `NET_SendPacket`, whose failure path takes
  the `g_pcls.state == ca_dedicated` branch on every dedicated server and calls
  `Con_Printf`. With the rcon-redirect capture gated on `KTP_IsGameThread()` since
  `.931`, an off-thread print lands in `Con_Printf_internal`'s `else` branch, and that
  branch calls `Con_DebugLog("qconsole.log", ...)` whenever `con_debuglog` is set —
  which `-condebug` makes the fleet default. Three pieces of shared state were exposed
  there: a `static char data[8192]` format buffer two threads could interleave into, a
  `static FILE*` plus `static char[MAX_PATH]` path cache whose reopen branch could
  `FS_Close` a handle another thread was writing through, and the engine FS layer
  itself, which is not thread-safe against main-thread map loads — the reason the
  `.927` async log writer owns its own `FILE*` through plain stdio.

  A thread-identity gate cannot close this, which is why the `.931` gate did not: the
  off-thread line reaches that branch *because* the capture is gated, so gating harder
  only discards the diagnostic — and a failed Steam `sendto()` is exactly the event
  someone would later want logged. The write is kept and made safe instead:

  - The format buffer moves to the stack. Removing that `static` is the line that
    actually fixes the interleaving.
  - The handle is opened once and published with a release store, read with an acquire
    load, and never reopened. `s_condbgName` is written before that store and never
    again, so an acquire-load of the handle makes the name stable for every reader.
  - `FS_Open`/`FS_Close` are confined to the game thread, because opening walks the
    search paths and mutates the filesystem's open-file list. **Writing is not the
    same, and that is what keeps this small:** `FS_FPrintf` and `FS_Flush` reach only
    that handle's own `FILE*` (`FileHandle_t` *is* `FILE*`), so they are exactly as
    thread-safe as the stdio calls underneath them and need no gate.
  - The destination is therefore byte-identical to before. An earlier cut of this fix
    resolved the path with `FS_GetLocalPath` and took a raw `fopen`; that is wrong and
    is now warned against at the call site. `FS_Open("at")` writes to the first search
    path that *allows writing*, while `FS_GetLocalPath` returns the first one a `stat`
    *hits*, pack files included — so the two disagree as soon as a `qconsole.log`
    exists earlier in the search order, silently moving the file HLStatsX tails, and a
    pack hit yields a `<path>pak0.pak/qconsole.log` that `fopen` can never open, losing
    every line for the session.
  - Lines lost for any reason are counted on a new `condbg_drops=` field: an off-thread
    print before the handle existed, a failed open, or a failed write. Counting the
    failed *open* matters most — without it a `qconsole.log` that is never written
    reports zero and reads as perfect health. Appended *after* `writer_alive=` on the
    `[KTP_PROFILE] io:` line so no existing field shifts position. Nonzero is also the
    only in-engine evidence that a background thread has printed at all.
  - A call with a `file` other than the published one — which no shipped caller makes,
    every one passes `"qconsole.log"` — takes a per-line open/write/close on the game
    thread instead of reopening the cached handle, opening the same way the cached path
    does so both land in one place.

  Observable behaviour is unchanged: same call, same handle semantics, same per-line
  flush, so a tail-based reader still sees lines immediately.

  ⚠ For a line the GAME thread prints. An off-thread one is now refused and counted
  rather than taking `FS_Open` itself, so a `qconsole.log` line count is not comparable
  across this cut — fewer lines after it, and interleaved ones before.

  The off-thread guarantee holds for a background thread joined before the filesystem
  is released. `Steam_Shutdown()` runs only via `Host_ShutdownServer`, which
  early-returns while `g_psv.active` is false, so a teardown in the window between
  `Steam_Activate()` and `g_psv.active = TRUE` leaves the thread unjoined and writing
  through a dead handle — unchanged by this fix, and stated at the call site rather
  than implied away.

  **Not fixed here, and deliberately:** the write is still synchronous on the game
  thread. That is the separate latency exposure recorded as a known limitation in
  `CLAUDE.md` (`conprintf_worst=` ~4.2 ms/week worst), and offloading it onto the
  `.927` ring is a larger cut than the race needed — the ring's writer owns one
  `FILE*` bound to a `Log_Open` session, so a second sink means either a second thread
  or a lifecycle change to the hottest log path on the fleet. The correctness half does
  not depend on it.

  **Whether this has ever fired in production is not established by this change.**
  `grep -c 'NET_SendPacket: ERROR:'` across the 24 hosts' logs is the read that would
  say, and it is an operator read. If it is zero over a long window this is a
  latent-correctness fix, and it should be priced that way.

  Incidental, found while editing the adjacent lines and corrected in the same change:
  two comments named the wrong sink for `g_ktp_file_io_frame` / `file_worst=`
  (`sv_main.cpp` at the `io:` print and `sv_log.cpp` at the extern). That timer wraps
  the **server L-log** write — `FS_FPrintf((FileHandle_t)g_psvs.log.file, ...)` or its
  ring enqueue — and both comments said `qconsole.log`, which is a different sink and
  is `conprintf_worst=`. `CLAUDE.md`'s field list already described it correctly, so
  the defect was in the code comments only. It mattered more after this change, which
  removes the last `FS_FPrintf` to `qconsole.log` and would have left the comments
  naming a call that no longer exists.

### Documentation

- **README said `ktp_profile_spike_phase_share` is "set in no shipped `.cfg`" and that
  went stale the moment the config repos merged it.** `KTPInfrastructure`#687
  (`config/online/dodserver.cfg.example`) and `KTPDoDServerConfig`#20 (its canonical twin)
  both now persist the cvar at the engine default `0.25`, which this README itself asked
  for: *"to make `0` durable, write it into `dodserver.cfg`"*. Making it durable is now
  editing that line rather than adding it. Also replaces *"reverts at the next restart"* in
  the cvar table — the revert happens at the next `changelevel`, which re-execs the config
  and reports nothing, and that is sooner and quieter than a restart. ⛔ States the half a
  merged template does not reach: a running instance execs its own `dodserver.cfg`, pushed
  from a distributor on the KTP fleet, so the value arriving on a server is a deploy.

### CI

- **The cross-thread console rule now reds CI instead of being written down.**
  `sv_steam3.cpp` has carried *"the Steam thread must never reach `Con_Printf`"*
  since `.913`, and 34 lines below it the thread's send loop called
  `NET_SendPacket`, whose `ca_dedicated` failure branch logs through exactly that
  path. The comment was true, documented, and violated by the same file pair for
  eighteen builds; the race itself is closed above, but nothing made the rule
  fail when it is broken — which is why a comment was not enough the first time.

  `.github/scripts/con_thread_safety.py` (job *Cross-thread console invariants*)
  reds on:

  - the buffer `Q_vsnprintf` writes into not being declared inside
    `Con_DebugLog`'s body — anchored to that buffer rather than to the absence of
    `static` in the body, because **moving the declaration to file scope restores
    the shared buffer in full and leaves the body with no statics at all**;
  - a handle that is not `std::atomic`, published without a release store, read
    without an acquire load, or stored as anything but the handle just opened —
    all checked **per access and per statement**, so one platform arm cannot pass
    on the other's token and an 80-column wrap is not a missing memory order;
  - the cached handle being **closed or un-published**. This is the
    use-after-free the design forbids, and *"the write failed, so close it and
    let the next line reopen"* is what the mistake looks like when someone means
    well;
  - any `FS_Open`-family or raw `open` call reached with no `KTP_IsGameThread()`
    refusal ahead of it — the refusal must actually **return**, because keeping
    the test and the counter while deleting one `return;` re-opens the off-thread
    path and is the cheapest possible regression;
  - an off-thread refusal that does not increment `g_ktp_condbg_drops`, and the
    write through the cached handle not being tested with a failure counted;
  - an `FS_GetLocalPath` + raw `fopen` swap;
  - an rcon-redirect capture in `Con_Printf_internal` not gated on the game
    thread, in **whatever order** the condition is written;
  - `g_ktp_conio_*` not atomic **at their definition** — an `extern` declaration
    satisfies a substring search while the real definition is unchecked — or
    `condbg_drops=` no longer printed from that counter on the `io:` line;
  - a `Con_Printf`/`Con_DPrintf`/`Con_DebugLog`/`Con_SafePrintf`/`Sys_Printf` in
    **any** body the Steam thread reaches: the thread function, the refresh
    publisher it calls, the callback enqueue, and the `On*` handlers this file
    documents as *"called from background thread via Steam API"*. The `.913` bug
    was a violation one frame **down** from the comment, so a rule reading only
    the thread body would mechanize the one shape of the bug that did not happen
    — and banning `Con_Printf` while leaving `Sys_Printf`, which it funnels into,
    is a one-token bypass;
  - deletion of the note above the send site that names the one deliberate
    exception.

  Controls, so a blind run cannot pass: each file must be found and clear a size
  floor, each body must be located and **closed** and non-trivial, handle
  accesses and refusals must be present in plausible numbers, and the body finder
  must **refuse** a name that is not in the file. A rule with nothing to judge
  raises, and every raise — plus any unexpected exception — exits **2**, not 1,
  so a dead probe is never confusable with a verdict. Comments are stripped
  **statefully** (shared with `rehlds_api_prefix.py`): a per-line regex lets a
  brace inside a multi-line comment close a body early, after which every rule
  judges a prefix of the function and the gate reports that all invariants hold
  over code it never read. `#if 0` blocks are treated as dead.

  `--selftest` mutates the real sources in a temp tree **per assertion** and
  asserts each mutation is rejected, each legitimate refactor is not, and the
  unmutated copy passes; CI runs it before the verdict, because a gate nobody has
  watched fail is not a gate. Real sources rather than a fixture on purpose: a
  fixture is simpler than production and stops catching the shapes production
  has.

  ⚠️ A red here informs until the job is added to `main`'s required status checks
  beside the header-drift one.

  Source-only — no engine binary change, so no version bump.

## [KTP-ReHLDS `3.22.0.1030`] - 2026-09-29

Fielded as `3.22.0.1030-dev`, built from `d9880f647` (the main commit at that build number; the base
was not recorded). The earliest fielded build after `.931` on record, so an entry here may have
reached the fleet in an earlier build.

### Added

- **`[KTP_PROFILE] push:` — pushers that failed to move because something was in the way.**
  Players report getting stuck in doors as they open or shut, and until now that left no
  server-side trace. `SV_PushMove` and `SV_PushRotate` are the only engine paths that call
  `pfnBlocked`; each now also bumps a counter, after the stock rewind and before the stock
  `pfnBlocked` call. Nothing about the physics changes.

  ```
  [KTP_PROFILE] push: blocked=1412 rotate=1400 move=12 episodes=6 pushers=3 untracked=0 client_blocks=1405 victims=2
  [KTP_PROFILE] push_detail: pusher_worst=87(func_door_rotating/door_axis2) pusher_worst_n=1398 pusher_worst_episodes=2 victim_worst=4(PlayerA) victim_worst_n=1398
  ```

  - `blocked` = `rotate` + `move`: blocked physics frames, split by which push failed.
    `pfnBlocked` fires on **every** frame a pusher stays blocked, so this scales with
    `sys_ticrate` — one door held for one second on the fleet's grid reads as ~1000.
  - `episodes` — runs of consecutive blocked frames on one pusher, which does not scale with
    fps. A door that reverses on block and swings back into the player counts again. A run
    that spans an interval boundary counts once in each interval.
  - `pushers` — distinct pushers blocked this interval, keyed on edict index and map
    (`g_psvs.spawncount`). `untracked` counts blocks from pushers past the fixed table.
  - `client_blocks` / `victims` — blocks whose victim was a player, and how many distinct
    players. HLTV proxies are excluded. Grenades and dropped weapons count toward `blocked`
    and nothing else; corpses never reach `pfnBlocked` (the engine squashes their bbox).
  - `push_detail:` only prints when something was blocked. The pusher is named as
    `classname/targetname`, read at emit time; an entry from before a changelevel prints `-`.
    The victim name shares `send_detail_peak`'s stale-name caveat.

  `push:` prints every interval under `ktp_profile_frame`, so a zero reads as measured rather
  than absent. It is a new line type rather than new fields on `net:`, so the profile
  aggregator's regexes match none of it and its drift needles (`: [KTP_PROFILE] net`,
  `: [KTP_PROFILE] rewind`) do not fire on it — the aggregator ignores it until a parser
  is added.

  ⚠️ **This counts DETECTED blocks, and a block does not push anyone into a door.** On a
  block the engine puts the victim back where it stood and rewinds the pusher. A player
  left inside a door is either one the pusher never registered as in the way (the bbox
  prefilter or `SV_TestEntityPosition` said clear, and this line stays at zero), or one who
  was already overlapping it before the push. So a high count says a door was fighting a
  player; a stuck report with `blocked=0` points at the hull test, not at the block path.

  Cost: nothing when profiling is off; otherwise two to four increments and a linear scan of
  a short table, on a path that runs only while a pusher is blocked. `KtpPushTelemetry` tests
  cover the split, episodes, the changelevel key, table overflow, proxy exclusion and the
  interval reset.

- **`sv_unlag_estimator` (new, default `0`) — a steadier latency estimate for the rewind, built
  for an A/B on one instance pair.** At `sv_unlagsamples 1` the latency `SV_SetupMove` rewinds by
  is one packet's `ping_time`, so a jittery shooter's rewind depth follows every spike, and a
  2–4 ms client computes `ping_time ≤ 0` on a large share of its packets and is rewound by
  nothing. With the cvar at `1`, `SV_CalcClientTime` instead:
  - takes **one sample per acknowledged frame, at its first ack**. Later acks of the same frame
    only add the time since it went out, so they are not a round trip. A frame whose first ack
    is ≤ 0 is spent, not retried;
  - uses the **median of the last five positive samples**, so one spike does not move it;
  - **keeps the last good value** when a sample is ≤ 0 instead of returning 0. It still returns 0
    until the connection has produced one positive sample, and `SV_New_f` re-stamps
    `connection_started` every map, so the state restarts at each changelevel; the existing
    2 s connect grace still applies;
  - moves at most **20 ms per packet** toward the median, repeat acks included.

  `sv_unlagsamples` and its jitter guard are ignored while it is on. State is a per-slot parallel
  array; `client_t` gains no field, and no API or vtable changes.

  With the cvar at `0` the only new work is one float compare: everything after it is the stock
  function, untouched. `OffPathIsTheOriginalFunction` holds that — it runs `SV_CalcClientTime` and
  a verbatim copy of the pre-change function over the same frame sequence at nine
  `sv_unlagsamples` values and asserts bit-identical results. It also asserts that the sequence
  reaches the stock jitter-guard and empty-window zeros, that the off path never touches the
  estimator state, and that with the cvar on the same frames diverge — so the gate is proven to
  switch, not merely to be absent. ⚠️ **Edit that reference copy in the same change as any edit
  to the stock body**, or the test fails, correctly.

  ⚠️ **Reading an A/B.** On an instance with the estimator on, `net:`'s `latzero`,
  `latency_worst` and `jitter_worst` describe the rewind input, not the raw round trip: they fall
  because the estimate is smoother, not because the network improved. If the telemetry batch's
  `subinterval` field is present, it too counts only packets rewound by latency 0, so it drops
  to near zero there by construction. The `rewind:` depth fields are computed from the estimate
  too, so compare the pair on within-shooter hit share only; the scoreboard ping (`SV_CalcPing`)
  reads the raw frames and is unaffected.

- **`[KTP_PROFILE] net:` — per-interval network / lag-compensation health record.**
  Every existing record type measures CPU time the server spent; none measures
  whether packets arrived or in what state the client is, which is where the
  recurring "not hittable / inconsistent hitreg" reports live. The new record
  surfaces state the engine already maintains per client — this is a formatting
  change, not new bookkeeping:

  ```
  [KTP_PROFILE] net: clients=10 unlag=1 lagcomp_off=1 ignorecmd_hits=2 drops=14 latzero=3 choke_peak=4 loss_worst=6 latency_worst=87.3ms jitter_worst=22.1ms maxunlag=300ms maxunlag_hits=18 maxunlag_excess_worst=412.7ms shadow=0ms shadow_hits=0 shadow_worst=0.0ms
  [KTP_PROFILE] net_detail: lagcomp_first=3(PlayerA) latency_worst=7(PlayerB) jitter_worst=7(PlayerB) maxunlag_excess_worst=7(PlayerB) shadow_worst=-1(-)
  ```

  Fakeclients and HLTV proxies are excluded from every field — a proxy's WAN
  link would otherwise dominate the loss/choke figures and read as a player
  problem. `clients`, `lagcomp_off` and the per-client windows are interval
  aggregates built at the packet sites, never a boundary-frame scan (the
  documented `send_detail` trap): a client who toggled `cl_lc 0` mid-interval
  or left before the boundary still shows up, and a new connection reusing a
  slot mid-interval starts a fresh window (generation-stamped by
  `connection_started`).

  - `clients` — slots that carried human traffic this interval.
  - `unlag` — `sv_unlag` state; without it, `lagcomp_off=0` under `sv_unlag 0`
    would read as "compensation is working" when it is off for everyone.
  - `lagcomp_off` — clients that ever had `!lw || !lc` this interval:
    `SV_SetupMove` bails before any rewind for them, so **their own shots get
    zero lag compensation**. The flags are userinfo-derived and an absent key
    reads as 0, so this can be nonzero on a client who changed nothing knowingly.
  - `ignorecmd_hits` — penalty-seconds under the `SV_CheckCmdTimes` clockwindow
    penalty (its loop is 1 Hz and re-fires while drift persists). Any nonzero
    value means `SV_RunCmd` discarded that client's movement for up to
    `clockwindow` (0.5 s) — the textbook rubber-band case, previously counted
    nowhere.
  - `drops` — residual `net_drop` summed over move packets: commands the engine
    synthesized from `lastcmd` because the real ones never arrived. Clamped to
    the engine's own `< 24` replay gate per packet, which also caps what a
    crafted sequence number could add.
  - `latzero` — packets from established clients processed with `latency == 0`
    (no usable ping sample): zero rewind for every shot in that packet. The
    first 5 s of a map are muted — `SV_SpawnServer` reallocates the frames
    ring, so every client legitimately reads zero until an update round-trips.
  - `choke_peak` — worst consecutive `chokecount` run (tracked at the increment;
    the counter resets on every successful send, so a boundary sample reads ~0).
  - `loss_worst` — worst client-reported downstream loss % (untrusted, but it is
    the client's own view of the path).
  - `latency_worst` / `jitter_worst` — interval peak single-packet latency, and
    the widest per-client min/max latency spread. At `sv_unlagsamples 1`,
    `latency` is one packet's RTT, so the spread is the per-shot rewind wobble
    the removed shadow-20 estimator tried to measure — obtained here for two
    float compares per packet instead of a 20-slot ring rescan.
  - `maxunlag` / `maxunlag_hits` / `maxunlag_excess_worst` — the active
    `sv_maxunlag` ceiling, how many rewinds it clamped this interval, and the
    **worst latency it clamped off**. A clamped rewind lands short of where the
    client actually shot, so these are the packets whose hitreg the client
    experiences as wrong. The magnitude is the point: 5 ms over the ceiling and
    700 ms over are different problems and a bare count cannot separate them.
    The excess sits behind the pre-existing 1.5 s hard cap on `clientLatency`,
    so it saturates at `1.5 - sv_maxunlag` — it is a floor on the real miss,
    not the raw overshoot. Counted only where a rewind actually happens:
    `SV_SetupMove` returns early for `sv_unlag 0` and for `!lw || !lc`, and
    those clients are already reported by `unlag` and `lagcomp_off`. The live
    clamp fires on `>=`, so a client sitting exactly on the ceiling is a hit
    with excess `0.0` — `maxunlag_hits` nonzero against
    `maxunlag_excess_worst=0.0ms` and slot `-1(-)` is a real state, not a bug.
  - `shadow` / `shadow_hits` / `shadow_worst` — with **`sv_maxunlag_shadow`**
    (new, default `0.0` = off) set to a candidate ceiling, how many rewinds
    that ceiling would have placed somewhere else and the **peak `targettime`
    divergence** it would have introduced. This sizes a `sv_maxunlag` change
    against live traffic before anyone makes it — the same method that
    validated `sv_unlagsamples 20 → 1` without touching live behaviour.

  Gated on the `ktp_profile_frame` master plus new sub-toggle **`ktp_profile_net`
  (default 1)** — default-on so the record appears wherever profiling is already
  enabled; `0` suppresses the lines only. `net_detail` is emitted only when it has
  a slot to name; slot names index a persistent array and share
  `send_detail_peak`'s stale-name caveat for clients who left mid-interval. All
  counters reset per interval in `KTP_ProfileResetInterval` (which also runs on
  the profiling enable transition), so nothing leaks across intervals or enable
  cycles; an interval that spans a changelevel covers both maps, and the ping
  windows deliberately survive the changelevel with the connections they belong
  to. Per-client state is a parallel array — `client_t` is ABI-exposed and gains
  no field; no vtable or `REHLDS_API_VERSION` change.

  The shadow ceiling is **arithmetic on the live pass, never a second rewind** —
  it reuses the `clientLatency`, `cl_interptime` and `targettime` the live path
  already computed and writes only to accumulators. Re-running `SV_SetupMove`'s
  entity walk is the expensive part and would have been the wrong shape. With
  `sv_maxunlag_shadow` at its `0.0` default the block does not execute at all,
  so it ships inert.

  Hot-path cost: one branch on the cached profiling bool plus a handful of
  compares and mask ops per incoming client packet, one compare on the (rare)
  choked-send path, one increment in the once-per-second `SV_CheckCmdTimes`
  loop, a compare plus (when the clamp engages) a subtract in `SV_SetupMove`,
  and a 32-slot scan once per interval. No `frames[]` walk anywhere.

- **`drops` and `latzero` are now attributed to a slot.** Both were server-wide
  totals with no per-client breakdown, which is the one thing the six-day sweep
  could not answer: 223,631 drops against 242,717 latzero, 66 % of populated
  samples carrying zero drops, and **77 samples carrying 23.5 % of all drops**.
  A burst that concentrated is a client problem; the same total spread evenly is
  a server problem, and the aggregate cannot tell them apart. `net_detail:` gains
  `drops_worst=<slot>(<name>) drops_worst_n=<n>` and the same pair for `latzero`
  — the worst slot and **its own count**, not the server total, because the
  attribution without the magnitude is half an answer.

- **`[KTP_PROFILE] rewind:` — did the rewind that judges a shot actually happen.**
  Every field in `net:` describes the network conditions a shot rode. None of them
  describes whether `SV_SetupMove` put the target back where it was, which is why
  *"the servers don't feel right"* has stayed unanswerable: the machinery reads
  intact (`unlag=1`, `lagcomp_off=0` fleet-wide) while the outcome is unmeasured.

  ```
  [KTP_PROFILE] rewind: attempts=4812 miss=37 skip=112 depth_worst=118.4ms dist_worst=204.6u
  [KTP_PROFILE] rewind_detail: miss_worst=7(PlayerB) miss_worst_n=31 depth_worst=7(PlayerB) dist_worst=4(PlayerA)
  ```

  - `attempts` — passes that got past every early return and tried to rewind.
    Misses are a subset, so successes are `attempts - miss`; counting both would
    have been two numbers that can disagree.
  - `miss` — **`SV_SetupMove`'s frame history could not reach `targettime`**
    (`i >= SV_UPDATE_BACKUP`, or the found frame is more than 1 s off). It
    already zeroed `truepositions` and set `nofind`, silently: **no target is
    rewound and the entire packet is judged against present-time positions.**
    This is a total lag-compensation failure for that packet and it was counted
    nowhere. Distinct from `latzero`, which is the same outcome by a different
    cause (no usable ping sample) — do not merge them.
  - `skip` — targets dropped from an otherwise good rewind by `deadflag` (dead,
    teleported, `EF_NOINTERP`). Those stay at their present position while
    everyone else moves back, which is the shot that visibly connects and does
    nothing. ⚠️ Counted once per **shooter-packet per dropped target**, so it is
    a rate that scales with player count — one teleporting target raises it by
    however many shooters were firing that interval. Read it against `attempts`,
    never as a headcount.
  - `depth_worst` — worst `realtime - targettime`, how far back a successful
    rewind reached. Directly comparable to `latency_worst`, and the pair is what
    shows a clamp or an interp setting eating the rewind.
  - `dist_worst` — worst distance, in world units, that a rewind moved a target
    from the position it actually occupies. This is the closest engine-side
    measure of *"how much of this hit is the rewind's opinion"*: at 200 units the
    shot's outcome is entirely a function of rewind accuracy. Accumulated
    squared so the hot path never calls `sqrt`; rooted once at the emit site.

  `rewind_detail:` slots name the **shooter** — the client whose `SV_SetupMove`
  pass it was — never the target that got moved. Gated on the existing
  `ktp_profile_net` sub-toggle; no new cvar. `rewind:` emits unconditionally so
  an all-zero interval is distinguishable from a broken emit, and
  `rewind_detail:` only when it has a slot to name.

  ⛔ **Engine-side only, deliberately.** Whether a bullet *hit* is a trace the
  game DLL runs, so the engine cannot report hit-registration directly. What it
  can report is whether the rewind those traces run against happened, how far it
  reached and how far it moved the target — and that is what this record is. A
  true hit/miss telemetry needs the DoD DLL side and is not in scope here.

- **The proxy exclusion, the slot bounds and the `net_drop` clamp now live in
  testable samplers** (`ktp_nettelemetry.h` / `KTP_NetSample*`, `KTP_Rewind*`).
  `ad8972e` exists because HLTV sets `cl_lw`/`cl_lc` and so trips these paths,
  and a proxy could win the worst-slot attribution; that was caught in review
  and could not have been caught by a test, because the exclusion lived at the
  call site. Every sampler now takes the slot and the proxy flag explicitly and
  drops proxies internally, and `ProxyContributesNothing` asserts it — with a
  non-proxy control, so it cannot pass against a sampler that does nothing.
  Behaviour-preserving: `SV_ExecuteClientMessage`'s packet-site block and
  `SV_ParseMove`'s `net_drop` line moved into the samplers unchanged.

- **`updates` / `updates_worst` — the delivered client-update rate, counted
  rather than derived.** `cl_updaterate` asks for a period; `SV_SendClientMessages`
  books the next send at `next_messagetime = host_frametime + next_messageinterval
  + realtime`, so on a frame grid of period P a client asking for T actually waits
  `⌈T/P⌉` whole frames. On the fleet's 1.000 ms grid (`sys_ticrate 1500`,
  `-absgrid`, `-pingboost 2`) that makes `cl_updaterate 102` a phase-locked
  **100/s**, not 102 — but that is arithmetic off the frame grid, and the engine
  has never counted what it sent. A board item previously put the same figure at
  "~97/s" from the same kind of reasoning and was wrong; the two readings were
  indistinguishable because neither was a measurement.

  ```
  [KTP_PROFILE] net: … shadow_worst=0.0ms updates=9968
  [KTP_PROFILE] net_detail: … latzero_worst_n=2 updates_worst=7(PlayerB) updates_worst_n=998
  ```

  - `updates` — datagrams handed to a client netchan this interval, summed over
    every slot. A **server** total: it divides by however many clients were
    connected, which answers a different question than the per-client rate.
  - `updates_worst` / `updates_worst_n` — the busiest slot and **its own** count.
    That number over the interval length is the delivered rate for one client,
    uncontaminated by the rest, and over `frames=` on the same emit block it is
    directly the frames-per-update ratio the quantisation argument is about.

  Counted at the one site that always transmits: `SV_SendClientDatagram` reaches
  `Netchan_Transmit` on every path, so one call is one update. The keepalive
  `Netchan_Transmit` for a client that is connected but not yet receiving entity
  updates is deliberately **not** counted — it is not an update. Fragmentation is
  below this: one update can leave as more than one UDP packet, so this counts
  updates, not wire packets.

  ⚠️ **`updates` is independent of `clients`.** `clients` comes from the packet
  site (traffic received), this from the send loop, so a client that receives and
  sends nothing appears in one and not the other. Proxies and fakeclients are
  excluded as everywhere else in this record. Hot-path cost is one call inside the
  send loop's existing profiling branch — a proxy test, a bounds test and two
  increments, on a path that runs at the update rate (~100/s per client), not per
  frame. Nothing new executes when `ktp_profile_frame` is 0.

- **Hit-registration telemetry batch: `net:` and `net_detail:` grow once, and a new
  `[KTP_PROFILE] net_session:` record rolls each connection up at disconnect.** The
  2026-09-11 bad-client analysis found the existing fields answering the wrong questions in
  four places: `latzero` was ~90 % one LAN-speed player, `latency_worst` was owned by loading
  clients, `drops` over-stated warping for every `cl_cmdbackup` client, and every `_worst`
  field names one client when the question is how many. This build fixes the measurements
  rather than adding a second set beside them.

  Every new field is **appended after the last existing one** (`updates=` on `net:`,
  `updates_worst_n=` on `net_detail:`). Nothing is renamed or reordered, so a parser that is
  not end-anchored reads old and new lines alike.

  ```
  [KTP_PROFILE] net: … updates=9968 subinterval=310 connecting=1 synth_ms=240 interp_cap_hits=0 interp_floor_hits=12 interp_diff_worst=1.7ms lat_pop=1/6/2/1/0/0/0 jit_pop=6/2/1/0/0
  [KTP_PROFILE] net_detail: … updates_worst_n=998 loss_worst=7(PlayerB) loss_worst_n=6 subinterval_worst=4(PlayerA) subinterval_worst_n=305 synth_worst=7(PlayerB) synth_worst_n=210 interp_diff_worst=4(PlayerA)
  [KTP_PROFILE] net_session: client=7(PlayerB) steamid=<auth id> dur=2412s pkts=241012 cmds=240877 drops=1210 latzero=3 subinterval=0 synth_ms=4180 ignorecmd_hits=2 latency_avg=84.2ms latency_max=191.0ms jitter_avg=3.1ms loss_avg=0.4 loss_max=6
  ```

  ⚠️ **Three existing fields change meaning at this build. Do not compare their series across
  it.**
  - `latzero` no longer includes sub-interval packets (below) or loading clients.
    `latzero + subinterval` reproduces the old figure minus loading clients.
  - `latency_worst` and `jitter_worst` no longer see clients that are not yet
    `fully_connected`. The 23–45 **second** maxima in the old series were those clients.
  - `clients` and `lagcomp_off` are unchanged: a loading client still carried traffic.

  **`subinterval` / `subinterval_worst` / `subinterval_worst_n`** — packets on a loaded client
  processed with latency 0 whose own frame *had* been sent, so
  `ping_time = realtime − senttime − next_messageinterval` came out ≤ 0: the round trip fit
  inside one update interval. At `cl_updaterate` 100 the subtrahend is ~10 ms, so a 2–4 ms
  client lands here on a large share of its packets. The rewind for those packets is still
  zero (a few ms short for a client whose true RTT is a few ms), but it is not degradation.
  `latzero` keeps the no-sample cases: a frame that was never stamped (`senttime` 0), and at
  `sv_unlagsamples` > 1 the jitter guard. Same grace periods as `latzero`.

  **`connecting`** — slots that sent traffic this interval before `fully_connected`. They are
  excluded from `latency_worst`, `jitter_worst`, `latzero`, `subinterval`, `lat_pop`/`jit_pop`
  and the session latency figures, and still counted in `clients`. The definition is engine
  state, not a time window: `SV_SendClientMessages` sends entity updates only to
  `active && spawned && fully_connected` clients, and `SV_WriteClientdataToMessage` is the only
  writer of a frame's `senttime`. Between `SV_WriteSpawn` (which sets `active`) and
  `SV_SendEnts_f` (which sets `fully_connected`) the client gets keepalives, which advance the
  outgoing sequence without stamping a frame, so an ack pairs with a stale stamp. A
  "first N seconds" window would still leak a slow precache; the flag ends exactly when real
  updates start.

  **`synth_ms` / `synth_worst` / `synth_worst_n`** — milliseconds of movement the server ran
  from stale input or skipped, per move packet: a gap up to `numbackup` (the client's
  `cl_cmdbackup`) is recovered exactly and adds nothing; a gap below the `< 24` replay gate
  replays `lastcmd` for `gap − numbackup` commands; a gap of 24 or more replays nothing and
  freezes the player for the whole gap. Each command counts `lastcmd.msec`, the client's own
  command duration, so this is in the client's clock and comparable across `cl_cmdrate`. A
  freeze is capped at 60 000 ms per packet — `net_drop` is client-influenced, and a silence
  past `sv_timeout`'s default would have dropped the client. ⚠️ **`drops` is unchanged and still
  counts the raw gap, recovered commands included**; the earlier description of it in this file
  ("commands the engine synthesized from `lastcmd`") was wrong, and `synth_ms` is the field that
  measures that.

  **`interp_cap_hits` / `interp_floor_hits` / `interp_diff_worst`** — `SV_SetupMove` derives
  `cl_interptime` from the usercmd's `lerp_msec`, caps it at 100 ms and floors it at
  `next_messageinterval`. These count per move packet which branch fired, and the widest gap
  between the lerp the client declared and the one that shifted `targettime` (ms on `net:`, the
  slot on `net_detail:`). A raised lerp counts as much as a lowered one. Same population as
  `rewind: attempts` — shooters that passed `SV_SetupMove`'s early returns. `cl_interptime` is a
  local, not a cvar, so no KTPCvarChecker change goes with this.

  **`loss_worst` / `loss_worst_n`** on `net_detail:` — the slot that reported `net:`'s
  `loss_worst`, and its value. The first slot to reach the peak keeps it on a tie.

  **`lat_pop` / `jit_pop`** — how many clients a latency figure describes, per interval. Each
  loaded client lands in one `lat_pop` bucket by its interval **max** latency:
  `none/<25/<50/<100/<150/<300/300+` ms, where `none` is a loaded client with no positive sample
  at all. `jit_pop` buckets the same clients by max − min spread: `<10/<25/<50/<100/100+` ms, so
  it sums to `lat_pop` minus `none`. Edges are lower-inclusive (exactly 25 ms is `<50`). This is
  the population view the worst-only fields cannot give; `net_session:` is the per-player view.
  Cost: 130–145 bytes per `net:` line, about 1.2 MB per instance per day at the default 10 s
  interval; `net_detail:` grows by about 150 bytes on the windows that emit it.

  **`net_session:`** — one line per human client, emitted from `SV_DropClient_internal` before
  the name and auth id are cleared, so kicks, timeouts, disconnects and shutdown all reach it.
  - `steamid` — `SV_GetClientIDString`, the join key to HLStatsX.
  - `dur` — seconds since `SV_ConnectClient`. The session starts there and **not** at
    `SV_New_f`, which re-runs on every map of the same connection.
  - `pkts` — packets through the packet sampler, loading ones included; `cmds` — new usercmds
    in move packets.
  - `drops` (clamped as on `net:`), `latzero`, `subinterval`, `synth_ms`, `ignorecmd_hits`
    (penalty-seconds) — the whole connection's totals.
  - `latency_avg` / `latency_max` — over loaded, positive samples; `jitter_avg` — mean
    |Δlatency| between consecutive positive samples (unsmoothed).
  - `loss_avg` / `loss_max` — client-reported downstream loss %.

  A client who is never worst in any 10 s window but bleeds steadily all match shows up here,
  which no `_worst` field can do. ⚠️ Accumulated only while profiling is on, and emitted only if
  profiling and `ktp_profile_net` are on at disconnect — a session that spans a toggle reports
  the profiled part. Proxies, fakeclients and sessions with nothing sampled emit nothing. A
  reconnect that reuses a slot without a drop starts a new session and discards the old one.
  Per-client state is a parallel array (`client_t` gains no field) that the interval reset
  never touches.

  **Correction.** The ping windows do **not** survive a changelevel, as the `net:` entry above
  and a source comment said: `SV_InactivateClients` clears the flags `SV_New_f` checks, so
  `SV_New_f` re-stamps `connection_started` on every map and each window restarts. Harmless for
  per-interval fields; it is why the session rollup starts at `SV_ConnectClient`.

  The inline loss peak and `ignorecmd_hits` increment moved behind `KTP_NetSampleLoss` and
  `KTP_NetSampleIgnoreCmd` with the same proxy exclusion. `KTP_NetSampleMove` wraps
  `KTP_NetSampleDrops` unchanged. Hot-path cost with profiling on: a few flag tests and adds
  per packet, one call per move packet and per rewind pass, one extra 32-slot scan per interval,
  one line per disconnect. Nothing new executes with `ktp_profile_frame` 0 except the session
  begin/take at connect and drop.

### Verified — `lagcomp_first` has always been `-1`, and that is the healthy value

`lagcomp_first` reads `-1` on **every** `net_detail:` line the fleet has ever
emitted (measured 2026-09-03 across all five game hosts, on the logs retained
that day: 44,669 `net_detail:` lines, `lagcomp_first=-1` on all 44,669 and the
only distinct value; `lagcomp_off=0` the only distinct value across 1,583,386
`net:` lines).

⛔ **It is not dead code and must not be deleted to "clean it up".** The write at
the packet site is in the same guarded block that sets `g_ktp_net_seen_mask`, and
that mask is provably live — the sibling fields on those same lines
(`latency_worst`, `jitter_worst`) carry real slots and real player names. The
block runs; only the `!lw || !lc` predicate is never satisfied, because nobody
plays with `cl_lw`/`cl_lc` off, HLTV pins both to `1` and is excluded anyway, and
both default to `1` in the client.

Corroborated independently: `KTPCvarChecker` 7.33 samples the same two userinfo
keys with deliberately matched semantics (absent key reads as `0`) and has logged
**0** `LAGCOMP_OFF` events against 468 `LAGCOMP_SAMPLER_OK` heartbeats.

🔑 **A `-1` from a correct predicate and a `-1` from a broken one are the same
character**, so the silence was unfalsifiable. `LagcompMaskPredicate` now pins it:
`lw=0` and `lc=0` each raise the bit, `1/1` does not, the bit is sticky across the
interval, and a new connection in a reused slot does not inherit it.

### Changed

- **`REHLDS_API_VERSION_MINOR` 15 → 16 — the fork's vtable has never matched the
  version it advertises.** `IRehldsHookchains` carries 69 pure virtuals against
  upstream's 56: `SV_UpdatePausedHUD` is **inserted at slot 42**, and 12 more are
  appended. Minor stayed at upstream's 15 throughout, so the handshake asserted a
  compatibility the layout does not have.

  This is not symbol resolution. `IRehldsHookchains` is pure-virtual and consumers
  call `vtable[N]` with `N` baked in at compile time; the only dynamic lookup is the
  `VREHLDS_HLDS_API_VERSION001` factory string, which succeeds either way. A
  mismatched pairing is therefore a **silent wrong-virtual-call**, not a load
  failure — anything past slot 41 dispatches to the neighbouring registry.

  The only guard is `minorVersion < REHLDS_API_VERSION_MINOR`, and it is
  one-directional: it fires when the **engine** is behind, never when a consumer is.
  With minor equal on both sides, both activation orders corrupted silently. Raising
  the engine to 16 converts the *modules-lead* order (new ReAPI/AMXX against the old
  engine) into a clean refuse-to-load. Engine-lead stays silent, so **the sanctioned
  activation order is modules-first.**

  Version-number only — no virtual was added, removed or reordered here, so the
  layout is byte-identical to `3.22.0.931`.

  ⚠️ **The next activation is a coordinated all-four-artifacts-in-one-swap wave**:
  engine + KTPAMXX core + ReAPI + DODX must stage together and swap at the same
  nightly restart. A partial wave that lands the engine alone leaves consumers
  advertising 15 against an engine at 16 — which still loads, silently, because the
  guard only checks the engine side.

### Added

- **`build_proxy.sh` — `proxy.so` now has a build path, and one that refuses an artifact
  the data server cannot load.** The top-level cmake has built the Proxy target on every
  `build.sh` run for months and the output was discarded every time, because
  `build_linux.sh` only searches `build/` for `engine_i486.so` and `hlds_linux`. That is
  how a merged HLTV fix sat undeployed for over a week in August 2026, and it is why the
  `.932` cut filed "gated on a deploy path existing first, which does not exist today".
  This is that path, committed — `build_linux.sh` is gitignored, so a clone cannot rely
  on anything in it.

  It builds in an `ubuntu:24.04` container rather than on the host, using the Proxy
  target's own `CMakeLists.txt` so there is no second copy of the compiler flags to
  drift. The pin is not hygiene: `proxy.so` is one file shared by all 24 HLTV instances
  on the data server (glibc 2.39), and a build on a newer distro links `GLIBC_2.43` and
  `GLIBC_ABI_GNU_TLS`, loads perfectly where it was built, and fails to load on the
  target — so every proxy dies at the next 03:00/11:00 ET restart and nothing records
  until a human notices. The failure is invisible on the build host, which is why the
  three checks run on every build and a failing artifact is moved to `.rejected` rather
  than left where someone could `scp` it:

  - no `GLIBC_x.y` above the target's (`sort -V`, because a string compare puts 2.43
    before 2.39),
  - no `GLIBC_ABI_*` tag, which is what the 2.43 build adds,
  - `DT_NEEDED` unchanged from the live artifact.

  `--verify <file>` runs the checks alone, on a binary this script did not build — a
  colleague's, or the one already live on the box. Same code path, so the build's
  verification and a hand check cannot disagree. Exercised both ways: against a real
  glibc 2.43 build all three checks fire; against the 24.04 build it passes.

  Not a deploy. Delivery needs root on another host and wants a canary first; that stays
  in the coordination repo's `NEIN-DEPLOY.md` as `dpl-ca4e`, and the script prints the
  exact commands so there is no gap between the two.

### Fixed

- **An HLTV demo stopped 26-59 s before the end of the half it recorded.** The demo
  client follows the spectator clock (`DemoClient::SendDatagram` takes
  `GetFrameByTime(GetSpectatorTime())` whenever a delay is set), so with `delay 60`
  the last minute of a level lives only in the world's frame buffer. `World::NewGame`
  frees that buffer on the next level's `svc_serverinfo`, and `ConnectionComplete`
  then closes the demo, so whatever the proxy had not yet played out is gone. An idle
  map rotation hides this — the server sits at intermission long enough for the
  spectator clock to catch up on its own — but a match `changelevel` at half end does
  not, and every official half's recording ended short. Measured over 24 S10 halves
  (2026-09-26): 26.5-58.5 s missing, median 48.9; 280 deaths and 55 flag-state events
  present in the database and in no recording. `Proxy::FlushDemoBuffer`, on world
  signal 1, writes the remaining frames before `Reset()` runs — the signal is fired
  for exactly this reason, immediately before the frames are freed, and was not
  handled. Director commands ride the broadcast, which has already stopped, so the
  flush pulls them by time range the way `World::SaveAsDemo` does; without that the
  recovered tail plays back with no camera direction. Live spectators are untouched:
  this is the demo client only, so the broadcast delay and the anti-ghosting it buys
  are unchanged.

  Reference build, against the data server's own toolchain (gcc 13.3.0 / glibc 2.39,
  Ubuntu 24.04) so the artifact cannot out-run the host's runtime — a build on a
  newer distro links `GLIBC_2.43` and `GLIBC_ABI_GNU_TLS` and will not load there:

  ```
  docker run --rm -v <repo>:/src:ro -v <out>:/out ubuntu:24.04       bash -c 'apt-get -qq update && apt-get -qq install -y g++-multilib &&                <the Proxy CMakeLists flags, no -flto>'
  ```

  md5 `ce896df1bd447c08b8b9f606507e9f31`, 491400 bytes, `DT_NEEDED` identical to the
  live artifact (`libsteam_api.so`, `libstdc++.so.6`, `libm.so.6`, `libc.so.6`) and no
  symbol version above `GLIBC_2.38`. Not deployed.

  ⚠️ `proxy.so` is a separate artifact on a separate host — one binary shared by all
  24 instances at `/home/hltvserver/hlds/proxy.so` on the data server, not part of
  the `stage-wave.py` fleet path. Verify with `scripts/demo_coverage.py`
  (KTPInfrastructure) against one official half after the swap: coverage should reach
  `context_live + 1200`.

- **HLTV rcon replies were empty or not, depending on leftover stack contents.**
  `Proxy::ExecuteRcon` (`HLTV/Proxy/src/Proxy.cpp`) captures command output at
  `outputbuf + 1` — `System::RedirectOutput` (`HLTV/Console/src/System.cpp:74`)
  memsets from the pointer it is given, so it zeroes `[1..1023]` and never touches
  `[0]` — but then formats the reply as `"%c%s"` from `outputbuf + 0`. Nothing in
  the program writes that byte. When it happens to be `\0` the payload truncates to
  nothing and the caller gets a well-formed packet carrying only the `A2A_PRINT`
  marker.

  The failure is deceptive: the command still executes and still prints to the
  console and the log, so it presents as an auth or dispatch problem rather than a
  formatting one.

  It is undefined behaviour that happens to work. Production's 2026-02-26 build
  gets a non-zero byte and replies correctly; a clean rebuild of the same commit
  (`bc30884`, Ubuntu 22.04, gcc-multilib) gets zero and **every** reply is empty.
  Measured A/B on that rebuild, two proxies, `status` × 25 each, swapping only
  `proxy.so`: stock `bc30884` produced `outputbuf[0] == 0x00`, a zero-character
  payload and 50/50 empty replies (6-byte packets: `NetSocket::OutOfBandPrintf`
  sends `Q_strlen(string) + 1`, so an empty payload puts 4 magic bytes, the marker
  and a NUL on the wire and nothing else); with this fix, `0x20`, a 410-character
  payload and 50/50 complete replies.

  Worth fixing on undefined-behaviour grounds alone, but it is not purely
  theoretical either. `hltv-api.py` is unaffected — it writes `status` to the
  cmdpipe FIFO and reads journald rather than speaking network rcon — while the
  DoD HUD overlay's broadcast-clock poller (`DoD-hud-observer`,
  `backend/src/handler/hltvSync.ts`) does poll the proxy over network rcon on a
  heartbeat. If a rebuild lands the other way, HLTV rcon goes silent on every
  instance at once and that poller blinds itself without a single error in any
  log.

  Fixed by making the byte deterministic rather than by sending `outputbuf + 1`.
  That extra byte is a pre-existing HLTV-only quirk, not a stack-wide convention:
  the engine's own `A2A_PRINT` replies (`sv_main.cpp`) carry no such byte, HLTV's
  own readers skip exactly one (`Proxy::ProcessConnectionlessMessage`,
  `Server.cpp` `A2A_PRINT`), and the KTP rcon parsers in `KTPInfrastructure`
  (`tests/smoke/rcon.py`, `scripts/ktp-verify-deploy.py`) strip five. So
  `outputbuf + 1` would make this reply byte-identical to the game server's and is
  a reasonable follow-up. It is not taken here only because it shifts the wire
  format for consumers already written against HLTV's current shape — the overlay
  clock poller above strips six — which is a separate change needing its own
  consumer sweep. Keep the format, make the byte deterministic.

### Added

- **`status` now reports the broadcast serve clock.** It printed the live world
  clock and the `Delay` cvar, but not `m_ClientWorldTime` — the value that actually
  decides which frame a spectator receives. Consumers aligning to the broadcast had
  to infer the serve point as `GetTime() - Delay`, which is the target `RunClocks`
  aims at rather than a measurement of where the clock sits, and which is only
  valid while the clock has not sagged (`RunClocks` carries three corrective
  branches precisely because it can).

  One line in `Proxy::CMD_Status` printing the already-exported
  `Proxy::GetSpectatorTime()` alongside a fractional world time. Purely additive —
  no existing field changes. Verified against the existing parser: `Game Time`,
  `Delay`, `Map`, `Server Name` and the proxy counts all still extract unchanged.

  The fractional world time matters on its own. `Game Time MM:SS` is truncated, so
  anything deriving a clock from it runs 0–1s low, one-sided, never high. Because a
  poller's interval is fixed and the world clock advances 1:1 with wall time, every
  sample lands on the same sub-second phase — so the error presents as a stable
  *per-server constant* rather than as jitter, which is easy to mistake for a
  calibration offset. Two proxies on one host, same binary, sampled together:
  `Game Time 07:40` against a true `460.53` (0.53s lost) and `03:49` against
  `229.01` (0.01s lost).

  No engine binary changes, so no version bump; `HLTV/Proxy` only.

### Documentation

- **`extensions.ini` was documented at a path that doesn't exist, with contents
  that wouldn't load.** README and `CLAUDE.md` said to create
  `rehlds/extensions.ini` containing `ktpamx/dlls/ktpamx_i386.so`. The loader
  reads `"%s/addons/extensions.ini"` against `com_gamedir` (`sys_dll.cpp:1067`,
  fallback `:1073`), and resolves each line as `com_gamedir/<line>` (`:1123`) —
  so the real file is `dod/addons/extensions.ini` containing
  `addons/ktpamx/dlls/ktpamx_i386.so` (verified on a live fleet host). Both
  halves were wrong, and both fail *silently*: `:1077` returns without error when
  no config is found, degrading the server to vanilla HLDS. Corrected here and in
  four other docs across the stack.

- **Build instructions targeted a script clones don't get.** The only documented
  build ran `build_linux.sh`, which is gitignored (it hardcodes a box-specific
  auto-stage path), and gave output paths from before the repo layout was
  flattened. Now documents `bash build.sh -j=$(nproc)` with the real artifact
  paths `build/rehlds/engine_i486.so` and `build/rehlds/dedicated/hlds_linux`,
  and explains that the wrapper is maintainer-only.

- **Two more build paths that don't resolve from a clone.** The compiler-options
  snippet said `cd rehlds && ./build.sh` (there is no `build.sh` under `rehlds/`;
  it is at the repo root), and the Windows section pointed at
  `rehlds/msvc/rehlds.sln` (the solution is `msvc/ReHLDS.sln`). Both are
  post-restructure path drift.

- **Five KTP cvars existed only in code and `CLAUDE.md`.** README documented four
  of nine; missing were `ktp_profile_spike_threshold`, `ktp_profile_steam_detail`,
  `ktp_log_async`, `ktp_extension_loaded`, and `ktp_userinfo_hook` — three of
  which are the fleet's rollback switches and the deploy sentinel. README now
  carries a single nine-row cvar table.

- **Three releases of behavior missing from the README.** Added the .927 async
  log-file writer and the .928 `KTP_ExtensionShutdown` / `KTP_ClearAllHooks`
  teardown contract; annotated the `SV_Rcon` hook row with the .928 firing-contract
  change (every attempt, real validity — was success-only) that KTPAdminAudit
  depends on.

- **Version stamps.** README header `3.22.0.923` and Version Information
  `3.22.0.917 (2026-04)` → `3.22.0.929`. The Verify-Installation sample banner no
  longer hardcodes a version an operator could never match — it shows
  `<APP_VERSION>` and states the rule already in `CLAUDE.md`: verify a deploy by
  the md5 of `engine_i486.so`, not the banner.

- **KTPAMXX compatibility floor** raised from `2.6.9+` to `2.7.21+`, the version
  that actually exports `KTP_ExtensionShutdown`. Below it the .928/.929
  shutdown-safety work is inert.

- **`3.22.0.924` had no CHANGELOG entry** — the `-absgrid_probe` Stage C probe
  (`1ef655f`, 2026-05-11) shipped and is still live in the tree. Entry added.

- **`CLAUDE.md`: stale profiling field name.** The sample output showed
  `phys_detail:` with the pre-.929 caveat about it being an instantaneous
  last-frame sample; .929 renamed it `phys_detail_peak` and made it report
  interval peaks. Also un-staled the .928 section's "NOT yet fleet-deployed" /
  "KTPAMXX exports no such symbol yet" framing, and corrected the deploy-target
  line to the current 24-instance fleet (Chicago's 5th instance was deleted, not
  disabled).

- README now points at the in-tree `README-UPSTREAM.md` from § Related Projects.

## [KTP-ReHLDS `3.22.0.931`] - 2026-08-14

Things that reported something untrue, and protections that were never wired up. Profiling telemetry
that could not attribute a spike; a documented rcon-shutdown block that no code read; three
cross-thread hazards left over from moving work onto the Steam thread in `.913`; and an OOM-guard
wave that missed two allocations in a function it had already touched.

**Verify by md5, not by banner.** `appversion.h` is generated from the git commit count, so the
console stamps a higher number than the title above. This cut ships **one** artifact,
`engine_i486.so` — confirmed by rebuilding `hlds_linux` and hashing it identical to `.930`.

### Fixed

- **All four per-phase spike counters were the same number, so phase attribution was
  impossible** (`sv_main.cpp`). `[KTP_SPIKE_READ]`, `[KTP_SPIKE_PHYS]`, `[KTP_SPIKE_SEND]` and
  `[KTP_SPIKE_STEAM]` were emitted unconditionally inside the rate-limited spike block, so every
  spike produced every line. The aggregator counts those lines into
  `ktp_telemetry_metrics.spike_{read,phys,send,steam}` — four columns that were therefore four
  copies of the spike count. Measured across the whole post-`.930` corpus: all four equal in
  **5,027 of 5,027** rows, sums 1,862/1,862, maxes 20/20.

  Each detail line is now gated on its phase owning at least `ktp_profile_spike_phase_share` of
  the frame (default `0.25`).

  `[KTP_SPIKE_IO]` is gated differently, and none of the differences is cosmetic. It uses the **worst
  of its two sinks, not their sum**: `logaddr` and `file` are timed *inside* the `logio` span
  (`sv_log.cpp` opens at function entry and closes at exit), and `Log_Printf`'s console echo puts
  most of `conio` there too — so adding the fields double-counts and would have run the gate at
  roughly half the configured share. It also emits whenever the frame took a **major page
  fault**, because `faults=` is carried on no other line and a fault-driven stall costs no I/O
  time; gating on time alone would have suppressed it in exactly the case it was added to explain.
  And it emits whenever **none of the four phase gates opened**. `misc1`, `post` and `gap` have
  no detail line of their own, so without that clause a spike dominated by one of them would carry
  no attribution at all — the one shape the aggregator cannot explain. Every spike gets at least
  one detail line.

  The umbrella `[KTP_SPIKE]` line is unchanged and still carries every phase on every spike, so
  a gated-out phase loses no data — `spike_signatures.py` already derives the dominant phase
  from that line alone, and its docstring already described the per-phase lines as
  "sub-threshold-gated". This makes the engine match the contract the consumer was written
  against.

  ⚠️ **The counters change meaning, so they are not comparable across this boundary.** Before
  this cut a column meant "spikes"; after it, "spikes this phase was material in". Historical
  rows are not wrong, they answer a different question.

  ⚠️ **A presence census cannot detect this class of defect.** The release check that missed it
  asked whether the columns had moved off zero — they had. Degeneracy needs an equality check
  (`SUM(spike_steam = spike_send)`), not `SUM(spike_send > 0)`.

- **`[KTP_PROFILE] send_detail` reported the interval's LAST frame, never its peak**
  (`sv_main.cpp`). `g_ktp_send_worst_client_time/slot/count` reset at the top of every profiled
  `SV_SendClientMessages`, so the ~10s summary printed whichever frame happened to cross the
  boundary. A mid-interval send spike was overwritten hundreds of times before the print: the
  `peak: send=` field showed the spike while `send_detail` read baseline and never named the client
  responsible.

  Added interval-peak shadows, mirroring the `phys_detail_peak` fix that closed the identical defect
  for the physics phase. The roll-up runs **once per frame rather than once per client**, so the peak
  carries the client count of the frame that produced it rather than a separate maximum. The line is
  renamed **`send_detail_peak`** so old and new logs cannot be read as the same metric.
  `[KTP_SPIKE_SEND]` keeps the per-frame values, which is correct for a per-frame line.
  ⚠️ The slot indexes a persistent array, so a client who disconnects mid-interval leaves a **stale
  name**, not an invalid read.

- **The `conprintf_worst` tripwire could print garbage, because its counters were racing**
  (`sys_dll.cpp`, `sv_main.cpp`). `Con_Printf` did an unsynchronized read-modify-write on two plain
  `double`s, and it is reachable from the **Steam background thread** (`sendto` error path, fleet-live
  since `.913`) and from the `-netthread` receive thread. On this 32-bit build a torn 8-byte read
  prints an absurd value on the `[KTP_PROFILE] io:` line — and `conprintf_worst` is the documented
  tripwire for the qconsole.log synchronous-write exposure, so corruption there either **fires or
  masks** a monitored alert.

  Both counters are now `std::atomic<uint32>` **microseconds** (`g_ktp_conio_frame_us`,
  `g_ktp_conio_worst_us`), matching the existing `g_ktp_fileq_worst_us` pattern. Storing integers
  removes the torn-double failure entirely rather than narrowing it. The worst-value update stays a
  relaxed load/compare/store, the same benign race as `fileq_worst`: a lost sample is possible, a torn
  read is not. Renamed with a `_us` suffix deliberately, so the compiler had to visit every call site
  — a silent type change under the same name would have compiled with wrong units at the print sites.

  ⚠️ **Integer microseconds quantize, which the `double` did not.** The conversion truncates, so a
  sub-µs `Con_Printf` records `0`: `conprintf_worst` cannot resolve below 1µs, and the frame
  accumulator behind `conio=` on `[KTP_SPIKE_IO]` under-reports a burst of cheap prints by up to
  ~1µs each. Accepted, not overlooked — both fields exist to catch millisecond-scale write stalls,
  and the resolution they lose is well below anything that would fire them.

- **`quit` / `quit_restart` / `restart` over rcon killed a live server, while a comment claimed
  they were blocked** (`host_cmd.cpp`, `sv_main.cpp`). `g_bRconCommand` was set around every rcon
  command execution and **read by nothing** — the protection its own comment documented had never
  been implemented, so anyone holding the fleet rcon password could end a match in progress. `quit`, `exit`,
  `_restart`, `restart`, `reload` and `shutdownserver` now refuse when the command came from rcon.
  ⚠️ **Not airtight, and the message says so rather than implying otherwise:** `alias` and `exec`
  dispatch through the Cbuf and run *after* `SV_Rcon` clears the flag, so a determined caller can
  route around it. This stops the accidental and the scripted case, which is the incident that
  actually happens.
  🔻 **`shutdownserver` and `reload` were missed on the first pass** and are arguably worse than
  `quit` — `shutdownserver` drops every client and tears the server down while the process
  survives, so it reads as a crash rather than a shutdown.
  🟢 **Nightly restarts are unaffected, verified rather than assumed:** LinuxGSM stops via `quit` on
  the local tmux console (`src_command`), and no infra script sends rcon quit/restart — checked with
  a control confirming those scripts do use rcon for other things.
  ⚠️ `Host_Restart_f`'s existing `cmd_source != src_command` check does **not** cover this: rcon
  executes with `src_command` too.

- **Two `Mem_Malloc` results in `HPAK_AddLump` were used unchecked** (`hashpak.cpp`), reopening the
  `FS_Read(NULL)` segfault class the `.921` OOM-guard wave shipped to close. With an existing
  `custom.hpk` near `MAX_FILE_ENTRIES`, each is a ~2.3MB allocation in a 32-bit process — reachable
  under heap fragmentation, and it lands at map change while draining queued spray uploads. Both now
  bail cleanly, closing the sibling handle and freeing the other directory buffer.

- **The Steam background thread was created with `new std::thread` on a `-fno-exceptions` build**
  (`sv_steam3.cpp`). On pthread exhaustion the constructor throws and the process aborts instead of
  degrading — the exact class already fixed in the `.927` log writer and deliberately avoided in the
  `-netthread` port. Now `pthread_create`/`CreateThread` with a checked return.
  ⚠️ It fails via `Sys_Error` rather than continuing: `.913` moved **every** Steam pump onto that
  thread, so there is no synchronous fallback left, and a silent continue would leave the server
  unable to heartbeat or authenticate with no symptom.

- **`NET_SendLong`'s `gSequenceNumber` raced between the game and Steam threads** (`net_ws.cpp`).
  `.913` moved `NET_SendPacket` onto the Steam thread; both can take the `NS_SERVER` split-packet
  path, and the `.913` note asserting this path is safe for concurrent calls was false. Now
  `std::atomic<long>`. The value is also snapshotted into a local — the old code incremented and
  re-read the global separately, so the packet header and the debug line could disagree.

- **The Steam thread could corrupt or steal an operator's rcon reply** (`sys_dll.cpp`, `host.cpp`).
  `Con_Printf` appends to the unsynchronized global `outputbuf` and can call `SV_FlushRedirect`,
  which sends a packet — and background threads reach it on `sendto` error paths. The redirect
  capture is now guarded by a game-thread identity check (`KTP_MarkGameThread()` at `Host_Init`).
  ⚠️ **The console copy usually survives; the rcon caller's copy never does, and the drop is
  uncounted.** At the default `sv_rcon_condebug 1`, `Con_Printf_internal` still reaches `Sys_Printf`
  during a redirect, so an off-thread diagnostic lands on the console. Under `sv_rcon_condebug 0`
  it does not: the print falls through to the non-redirect branch and survives only in
  `qconsole.log`, and only if the server runs `-condebug` (the fleet does). Either way it is absent
  from the rcon reply, which is the trade — a background thread's diagnostic was never the rcon
  caller's to begin with, and racing it into `outputbuf` was the bug.

- **`[KTP_SPIKE_READ]` discarded the cost of rejected packets** (`sv_main.cpp`) — the ban-filter and
  preprocess-refusal branches reset the timer without accumulating, so `recv`+`proc` could not
  explain `read=` during exactly the flood scenarios the line exists to diagnose.

- **Re-enabling `ktp_profile_frame` reused stale lifecycle state** (`sv_main.cpp`): a
  `prev_frame_end` from minutes earlier produced a nonsense first interframe reading, and a stale
  `last_log_time` made the first summary cover an interval that never happened.

- **Two `SV_ParseStringCommand` branches gated on `g_ktp_temporary_unpause` were dead**
  (`sv_user.cpp`). The flag is set *after* `SV_ReadPackets` and cleared at frame end, while all string commands parse inside `SV_ReadPackets` — so it is always 0
  there. The pause-time rate-limiter bypass never ran and the frametime-swap arm never executed
  (both arms called the same function anyway). Deleted rather than repaired; gate on `g_psv.paused`
  if the behaviour is ever actually wanted.
  ⚠️ The guard's second condition `pSenderClient != host_client` was also always false, so had the
  flag ever been set it would have disabled rate limiting for **every** client, contradicting its
  own comment.

- **`clock_gettime` sat outside the `__linux__` guard** (`sys_ded.cpp`), breaking the Windows build.
  Windows keeps the stock every-iteration console poll; the throttle exists for the Linux 1000fps spin.

- **Steam callbacks were dropped silently on a full queue** (`sv_steam3.cpp`) — *"should never
  happen"* with no counter is indistinguishable from *"never happened"*, and auth and policy
  responses come through there. Now counted, and emitted as **`[KTP_STEAM_CB_DROPS] lifetime=N`** on
  the profile interval, **only when non-zero**. ⚠️ Reported from the game thread via an accessor,
  never `Con_Printf` from the Steam thread — that is the very hazard fixed above.
  ⚠️ **It is a LIFETIME counter, so once non-zero it reprints every interval forever.** That is
  correct — the drop already happened and cannot be un-dropped — but it will read as a repeating
  alarm rather than a new event each time.

- Cleanups: `Q_snprintf`→`Q_strlcpy` on the per-log-line enqueue path (a full printf format-parse
  under the mutex for a plain bounded copy); removed three dead `ktp_profile_frame` externs; deleted
  `g_ktp_cached_sv_timeout`, a "cache" whose single consumer already read the cvar once per frame;
  and corrected the `Sleep_Never` comment, which claimed a default-mode fps the same file
  contradicts in `Sys_InitPingboost`.

### Added

- **`ktp_profile_spike_phase_share`** (default `0.25`) — minimum share of a spike frame a phase
  must own before its detail line is emitted. **`0` restores the previous always-emit
  behaviour**, which is the rollback lever: no binary swap needed.

  ⚠️ **The lever is not durable on its own.** The cvar is registered with no `FCVAR_ARCHIVE` and
  appears in no shipped `.cfg`, so a value set over rcon reverts to `0.25` at the 03:00 restart.
  For a rollback that survives the night, write it into `dodserver.cfg` — which is where
  `ktp_profile_frame` already lives, for this same reason.

## [KTP-ReHLDS `3.22.0.930`] - 2026-08-07

Two live production defects and two pieces of dead weight. The theme is mechanisms that
reported success while doing nothing.

**Verify by md5, not by banner.** `appversion.h` is generated from the git commit count, so
the console stamps a higher number than the title above. The md5 of the shipped binary is the
only identity that matters — and this cut ships **two** artifacts, `engine_i486.so` *and*
`hlds_linux`, because the signal fix lives in the launcher.

### Fixed

- **The engine's own auto-bans have been disarmed for roughly seven months, on 24 public
  instances** (`sv_main.cpp`, `server.h`, `net_chan.cpp`, `rehlds_security.cpp`). The KTP policy
  block on the `addip` console command was meant to stop untraceable operator IP bans. But
  rcon brute-force protection, the stringcmd/movecmd flood limiters and the
  incoming-decompression punish all reach the filter list by shelling out to that same command
  via `Cbuf_AddText("addip ...")` — so all seven call sites were silent no-ops. Console and log
  said `Banned...`, no filter was ever added, and the flooder reconnected instantly.

  Policy is now split from mechanism: `SV_AddIPFilterInternal()` holds the mechanism,
  `SV_AutoBanAddress()` is the entry point the protections call directly, and the console
  command keeps its block unchanged — `addip` and `removeip` are still refused.

  **Auto-bans do not run the client kick sweep.** Every caller already drops its own offender,
  and an rcon prober is not a client. That matters beyond tidiness: the sweep writes the globals
  `host_client` and `net_from`, and `SV_Rcon` is called as `SV_Rcon(&net_from)` — the parameter
  *aliases the global*. Sweeping inline would have redirected the `Bad rcon_password.` reply to
  whichever player occupied the last swept slot, and made the audit line and hookchain name that
  player's IP as the rcon attacker. Under the old deferred `Cbuf` path the sweep ran later, where
  both globals are dead, which is why the hazard appeared only on inlining. It is also invisible
  on an empty server. The sweep survives for the console path with both globals saved and
  restored around it.

  Each auto-ban now logs `[KTP_AUTOBAN] addr=<ip> minutes=<n>`. Previously the only trace was a
  `Con_DPrintf` needing `developer 1` — a mechanism that can permanently ban an IP should not be
  silent.

  ⚠️ **Config prerequisites, not optional.** `sv_rcon_banpenalty` defaults to `0` and `0` means
  *permanent*; a banned IP cannot rcon in to lift its own ban. The ban is keyed on the base
  address with the port stripped while the failure table is keyed adr+port, so a tool reusing one
  socket can permanently ban its entire host. `sv_rehlds_movecmdrate_avg_punish` and
  `sv_rehlds_stringcmdrate_avg_punish` default to `5` minutes and are not covered by the fleet's
  existing `*_burst_punish -1` lines — and the stringcmd limiter is documented in-tree as
  false-positiving during pause, which after this cut turns a kick into a timed ban mid-match.

- **Every signalled stop segfaults, fleet-wide** (`dedicated/src/sys_linux.cpp`).
  `Sys_SetupConsole` built a `struct sigaction` on the stack and set only `sa_handler`, leaving
  `sa_mask`, `sa_flags` and `sa_restorer` as garbage. The handler ran, set the terminate flag,
  then returned through a garbage restorer.

  The core is the lesser cost. The launcher's orderly exit — `Unmount()` and both
  `Sys_UnloadModule()` — never ran, so a signalled stop bypassed the `KTP_ExtensionShutdown`
  module-detach path that `.928` and KTPAMXX 2.7.21 exist to guarantee.

  It stayed invisible because LinuxGSM stops a server by typing `quit` into tmux, never by
  signalling. Only `pkill` / `kill` / `systemctl stop` / Ctrl+C reach it, which is why the
  2026-07-31 LAN monitor kills all read as crashes.

  `sa_flags` is deliberately left `0`: no `SA_RESTART`. This handler sets a flag and returns, so
  `SA_RESTART` would only mask the `EINTR` that lets the loop notice the shutdown request.
  Verified in the built `hlds_linux` at instruction level — `rep stos` zeroing 140 bytes
  (`sizeof(struct sigaction)` on i386), then `sigemptyset`, then the handler store.

### Added

- **`[KTP_SPIKE_SEND]` and `[KTP_SPIKE_STEAM]`** (`sv_main.cpp`), beside the existing per-phase
  spike lines and inside the same 1/sec gate. Consumers have parsed both phase names since day
  one but the engine never emitted them, leaving both phases structurally unobservable.
  `SEND` carries `clients`, `worst_slot` and `worst` — already collected, previously reachable
  only on the interval `[KTP_PROFILE]` line, so a send-dominant spike could not be attributed to
  a client. `STEAM` carries the aggregate only and says so: `ktp_t_steam` is a single span with
  no sub-phases, and padding the line out would imply detail nobody measured.

### Removed

- **The pause-transition nodelta scaffolding** (`sv_main.cpp`). `s_ktp_pauseTransitionFrames`
  forced nodelta for two send frames after every pause transition — a full entity update to every
  client — to guard a baseline invalidation that cannot occur.

  The proof, re-derived from source rather than inherited: `SV_ParseDelta` sets
  `delta_sequence` from `MSG_ReadByte()`, i.e. from the client's own packet, and
  `SV_CreatePacketEntities_internal` uses it to index `client->frames[]` and writes it back into
  the message so both ends agree. The baseline is whatever frame the client acknowledged.
  `SV_ExecuteClientMessage` resets it to `-1` at the top of every client message, so a stale
  positive across a pause transition is not even representable. The one case that genuinely
  needs nodelta — nothing acked yet — is still covered by the surviving `delta_sequence == -1`
  test.

  Deleted rather than narrowed. RH-10's per-slot variant was written and then dropped for this
  same reason, and leaving scaffolding in place invites the next person to refine it instead of
  removing it. `s_ktp_lastPauseState` went with it; it existed only to arm the counter.

---

## [KTP-ReHLDS `3.22.0.929`] - 2026-07-16

Two threads land together: the `SV_ClientUserInfoChanged` re-enable (the engine root
cause of the stale-name class) and the engine hygiene wave that had been parked on
`main` since 2026-07-08 waiting for a cut.

**Verify by md5, not by banner.** `appversion.h` is generated from the git commit count,
so the console will stamp a higher number than the title above — the two have drifted for
several cuts (.928 stamps `926-dev+m`). The md5 of the shipped `engine_i486.so` is the
only identity that matters.

### Fixed

- **`SV_ClientUserInfoChanged` hookchain is live again, behind `ktp_userinfo_hook`**
  (`sv_main.cpp`). The call site has been commented out since 2025-12-06 with
  *"TEMPORARILY DISABLED - investigating client kick issue"*, so in extension mode the
  game DLL was called directly, KTPAMXX's `client_infochanged` forward never fired, and
  `CPlayer::name` never refreshed — `get_user_name()` returned the connect-time name for
  the life of a session. That is the engine root cause behind every "stale name after a
  rename" report (`.kick` menus, `.ready`/`.confirm` text, batched Discord embeds); plugin-side
  "read the name live" fixes could never work, because the cache they read is the one that
  never updates.

  The hook was added **already disabled**, in the very commit that introduced it — it has
  never executed on this fleet, on any branch. So the disable records a development-time
  observation, not a production incident.

  The re-enable is an **if/else, not an added call**, and that is load-bearing: the chain's
  terminal (`SV_ClientUserInfoChanged_internal`) calls `pfnClientUserInfoChanged` itself, and
  `callChain` runs the terminal even with zero hooks registered — so restoring the hook
  *alongside* the surviving direct call would dispatch every name change to the game DLL
  twice. That is the most economical explanation for the original kick, though the enabled
  form never committed, so the actual 2025 trigger is unrecoverable. Either way, exactly one
  dispatch now happens on both branches.

  `ktp_userinfo_hook` (default `1`) is read per userinfo update, so `ktp_userinfo_hook 0`
  takes effect immediately — no map change, no restart, no binary swap — and the `0` branch
  is byte-for-byte the pre-.929 path. Same rollback shape as `ktp_log_async`, without the latch.

- **Hookchain registries unlink on destruction** (`hookchains_impl.{h,cpp}`). The KTP
  intrusive registry list linked every `AbstractHookChainRegistry` at construction but never
  unlinked. Most registries are process-long statics, but `MessageManagerImpl` `new`s and
  `delete`s message-hook registries at runtime (one per msg_id, freed when the last hook for
  that message unregisters), leaving a freed node linked for `KTP_ClearAllHooks` to walk and
  memset at shutdown — a heap use-after-free inside the mechanism added in .928 to make
  shutdown safe. Not currently reachable (no deployed plugin uses ReAPI's message-hook API),
  so this is pre-emptive. The destructor is `protected`, which turns an accidental
  `delete` through the base into a compile error rather than UB.

**Engine hygiene wave** (WARN/SUGG items from the 2026-07-06 Wave-2 assessment; committed
2026-07-08, held for this cut)
- **`ktp_silent_pause` latched per pause episode** (`sv_main.cpp` `SV_BroadcastPauseState`). The cvar was read fresh at every broadcast, so flipping it mid-episode could strand clients on the PAUSED overlay (loud pause + silent unpause) or send a stray `svc_setpause 0`. The mode is now latched when the pause broadcast fires and reused for the paired unpause. Behavior is identical whenever the cvar is stable across an episode — the fleet case: KTPMatchHandler's set-1-before-pause / set-0-after-unpause ordering already kept it stable across each pause→unpause pair.
- **`extensions.ini`: absolute Unix paths no longer silently skipped** (`sys_dll.cpp`). A lone leading `/` was treated as a comment, making the absolute-path branch dead. Comments are now `;`, `#`, or `//`.
- **`[KTP_PROFILE] phys_detail` → `phys_detail_peak`** (`sv_phys.cpp`, `sv_main.cpp`). The periodic line printed the last simulating frame's instantaneous startframe/entloop — baseline forever, useless for spike attribution. It now reports interval peaks, tracked inside `SV_Physics` so paused frames contribute nothing. `[KTP_SPIKE_PHYS]` unchanged.

### Changed
- **Per-frame `getrusage` snapshot gated on `ktp_profile_spike_threshold > 0`** (`sv_main.cpp`) — it only feeds spike-frame fault deltas, and was the one real syscall in the profiling hot path. No change on the fleet config (threshold 3).
- Extension-load sentinel bump uses `Cvar_DirectSet` instead of a name lookup.

### Docs/comments
- Control-op drop comments now state the wrong-file outcome (dropped CLOSE+OPEN pair = new map's lines land in the old map's file), not just the missing-file one (`sv_log.cpp`).
- `KTP_ExtensionShutdown` contract comment notes a dll listed twice in `extensions.ini` gets the callback twice.
- Pause-transition nodelta comment corrected: the counter of 3 yields 2 nodelta send frames.

### CI
- `ktp-ci.yml`: `actions/checkout` v4 → v6.

---

## [KTP-ReHLDS `3.22.0.928`] - 2026-07-06

**RCON audit completeness, extension shutdown callback, async-writer hardening** (fix wave from the 2026-07-05 full-stack review, Part 3)

### Fixed
- **`RH_SV_Rcon` hookchain now fires on EVERY rcon attempt with the real validity** (`sv_main.cpp`). It previously fired only in the success branch with `is_valid` hardcoded `true` — contradicting the documented contract — so bad-password / banned / no-privilege attempts (the security-relevant ones) never reached KTPAdminAudit or Discord. The command extraction is hoisted above the result switch (a malformed packet audits as `""`; the password is never included in the audited string). Failure audits fire BEFORE the packet redirect window so a handler's console output can never leak into the reply sent to an unauthenticated prober; success audits keep their exact .927 placement. One deliberate contract change on the success path: an empty-command valid rcon now audits with `""` (previously it wasn't audited at all). Failure-path throttling: at most one failure audit per second globally — that is the real guard; the per-IP tier (suppress addresses already accumulating in `g_rgRconFailures` or marked for rejection) is best-effort only, since the failure table fills solely on the bad-password path and its address compare includes the source port. **Plugin note:** KTPAdminAudit currently discards `is_valid=false` (safe to deploy .928 first); whenever it starts consuming failures, it must batch/dedup — 1/s = 60/min still exceeds Discord webhook limits.
- **`SetServerPause()` now calls `SV_BroadcastPauseState()`** (`rehlds_api_impl.cpp`) instead of carrying a byte-identical inline copy of the notify loop — the live `.tech` pause path no longer silently misses future changes applied to the centralized helper.

### Added
- **`KTP_ExtensionShutdown` extension callback** (`sys_dll.cpp`). `ReleaseEntityDlls()` now dlsym's each extension DLL for an optional `KTP_ExtensionShutdown` export and calls it BEFORE the dlclose loop, while every library is still mapped. Rationale: `Meta_Detach` never runs in extension mode and `pfnGameShutdown` reaches only the game DLL, so modules dlopened inside ktpamx (dodx/reapi/amxxcurl) got no teardown until exit-time destructors ran — after ktpamx's `MF_*` surface was unmapped (the CHI1 shutdown-segfault class; amxxcurl 1.3.12/1.3.13 patched it module-side with an atexit guard). Absent export = silent no-op, so this ships fully forward-compatible: the KTPAMXX side (exporting it and cascading real module detach) rides a future 2.7.2x bump.
- **`ktp_extension_loaded` sentinel cvar**. Counts extension DLLs successfully loaded from `extensions.ini`. An extension-load failure previously degraded the server to vanilla HLDS (no wall-fix, no cvar checks, no match handler) with a single console line; deploy/restart scripts can now assert `ktp_extension_loaded >= 1` via rcon.
- **Async-writer hardening** (`sv_log.cpp`): (1) OPEN/CLOSE control ops no longer share the drop-on-full fate of ordinary lines — a dropped OPEN meant the whole map's log file silently never existed (the main thread believes the session is open, every write lands in the writer's no-file branch, indistinguishable inside `logq_drops`). Control ops now briefly wait for a ring slot (bounded ~500ms; they are map-rate and already inside the blocking map-load window), and if the ring is still full the failure lands in a dedicated counter. (2) Writer-thread liveness probe: the writer ticks a heartbeat per op; the profiler reports it. New `[KTP_PROFILE] io:` fields: `ctl_drops=` (lifetime control-op drops, expect 0 forever) and `writer_alive=` (0 only if work is pending and the writer processed nothing for a whole profile interval).

### Docs/comments
- `SV_ParseCvarValue`: documented that `pfnClientCvarChanged` is **Value2-only by design** (the legacy `clc_cvarvalue` response carries no cvar name; AMXX's `query_client_cvar` always uses Value2 — a future direct `QueryClientCvarValue` caller would bypass KTPCvarChecker).
- Corrected the async-writer crash-durability comment: line-buffering means a crash normally loses only the in-flight line, but a crash DURING a writer stall also loses the queued backlog behind the stalled write.

### Why
Completes the engine-side items from the 2026-07-05 review: the RCON audit gap was the last KTP hookchain whose firing contract didn't match its documentation; the shutdown callback turns the fleet-wide "modules never detach" structural gap (root-caused during the CHI1 core analysis) into a solvable one; the writer hardening closes the only two silent-failure modes found in the .927 design review. No gameplay-path behavior changes; `ktp_log_async 0` legacy path untouched.

---

## [KTP-ReHLDS `3.22.0.927`] - 2026-07-02

**Async log-file writer — game thread never touches the log disk again**

### Added
- **`ktp_log_async` cvar (default `1`) + dedicated log-writer thread** (`sv_log.cpp`, `sv_log.h`, `host.cpp`, `sv_main.cpp`). The 2026-07-02 sink-split pull answered .926's question: the blocking sink is the **file write** — `FS_FPrintf` in `Log_Printf` stalled the game thread up to 167ms, dozens of >50ms hits per instance per week on ATL/DAL/NYC, including 114–165ms frame freezes during prime-time matches. fio pinned the root cause to the consumer Intel 530-class SSDs on those hosts (~20ms *median* fdatasync, 86ms max vs 0.04ms on Denver's DC S3700) — ext4 journal commits block the append. The UDP logaddress sink measured innocent everywhere (≤3.2ms) and stays inline.
- Design: the game thread enqueues formatted lines into a fixed 2048-slot ring (µs, mutex held only for a memcpy); a writer thread owns the log `FILE*` via plain stdio — never the engine FS layer, which isn't thread-safe against main-thread map loads. `Log_Open` still creates the file through FS (correct search path), then hands the `FS_GetLocalPath`-resolved path to the writer. Open/close are queued ops, so ordering across map-change rotations is preserved. A full queue **drops the line and counts it** — never blocks. Flush happens when the queue drains, off-lock. `Host_Shutdown` drains + joins. `ktp_log_async 0` restores the exact synchronous path; mode latches per log session at `Log_Open`.
- **`fileq_worst=`/`logq_drops=` fields on `[KTP_PROFILE] io:`** — writer-thread worst write (per interval) and lifetime dropped-line count, so the fix is verifiable from the same telemetry that found the bug: `file_worst` should collapse to enqueue-cost µs while `fileq_worst` absorbs the disk stalls.

### Why
Last measured software-fixable hitreg suspect from the 2026-06-11 audit. The alternative (tmpfs log path) loses crash durability and needs per-host mounts; enterprise-SSD swaps cost money. Making the engine immune to log-disk latency fixes all current and future hosts. No behavior change with `ktp_log_async 0`; log file content and line ordering are identical in both modes.

---

## [KTP-ReHLDS `3.22.0.926`] - 2026-06-16

**Hitreg-audit follow-up: split `logio` telemetry by sink; retire the audit-closed entity + unlag instrumentation**

### Added
- **`logaddr=`/`file=` fields on the new `[KTP_SPIKE_IO]` line + `logaddr_worst=`/`file_worst=` on `[KTP_PROFILE] io:`** (`sv_log.cpp`, `sv_main.cpp`). The 2026-06-16 load-confirmed spike pull (15,332 spikes / 4 days / 24 instances with real match traffic) found that a single `Log_Printf` blocked up to **163ms** on the busy instances — but the existing `logio=` field couldn't say *which* sink blocked. `Log_Printf` does two unrelated I/O operations: a `Netchan_OutOfBandPrint` UDP `sendto` per logaddress (HLStatsX → data server, can block on receive-buffer backpressure) and a `FS_FPrintf` to `qconsole.log` on disk. These are now timed separately so the next pull can attribute the tail and pick the proportionate fix — a non-blocking logaddress socket vs. tmpfs `qconsole.log` vs. the full async log-writer thread.

### Removed (audit closed — both questions answered by the 2026-06-16 pull)
- **Per-entity worst-think timing** (`sv_phys.cpp`): the 2-clock-reads-per-entity-per-frame loop instrumentation that populated `[KTP_SPIKE_ENT]`'s `worst=/classname=/idx=/movetype=` fields. The entloop spikes were conclusively attributed to `dod_control_point_master`'s think in the closed-source `dod_i386.so` (no KTP code leverage) — ongoing per-entity attribution is no longer needed. The `[KTP_SPIKE_ENT]` line is replaced by `[KTP_SPIKE_IO]` (I/O + page-fault fields only); a phys-dominant spike is still flagged by the retained `[KTP_SPIKE_PHYS] entloop=` field. `[KTP_PROFILE] worst_ent:` interval line removed.
- **Unlag shadow-20 estimator** (`sv_user.cpp`): the 20-iteration counterfactual loop in `SV_CalcClientTime` (`guard_zero`/`shadow20_zero` counters) that validated the `sv_unlagsamples 20 → 1` change. Validation is complete (`guard_zero=0` fleet-wide vs `shadow20_zero` in the thousands on busy instances), and it was the dominant cost in `SV_CalcClientTime` while profiling was on. `[KTP_PROFILE] unlag:` interval line removed.

### Why
The async log-writer-thread work was gated on "profiler shows log-correlated spikes" — the 6-16 pull cleared that gate (163ms tail), but `logio=` lumped the two sinks together. This split is the cheap diagnostic that decides whether the ~180-LOC thread is even needed or a one-line socket/mount fix covers it. Bundled in the same release: now that the audit's two questions (entloop attribution, unlag validation) are answered, their measurement scaffolding is retired so the hot paths carry no leftover profiling cost. Instrumentation only; gated on `ktp_profile_frame`; no behavior change on any path.

---

## [KTP-ReHLDS `3.22.0.925`] - 2026-06-11

**Hitreg-audit instrumentation: entloop spike attribution + unlag estimator telemetry**

### Added
- **`[KTP_SPIKE_ENT]` emitted on spike frames** (`sv_main.cpp`, `sv_phys.cpp`) — the 2026-06-11 hitreg audit found 50-165ms `entloop` spikes ~16-19×/day/instance fleet-wide, including during evening play, with no attribution beyond "the entity loop". Every `[KTP_SPIKE]` now also emits the worst single entity dispatch of that frame (`worst=` time, `classname=`, `idx=`, `movetype=`), the frame's accumulated `Log_Printf`/`Con_Printf` time (`logio=`/`conio=` — captured before the spike block's own emissions), and the frame's page-fault delta (`faults=min/maj` via `getrusage`, Linux only). Per-entity timing costs 2 clock reads per non-client entity per frame (~8µs/frame at 180 edicts), gated on the existing `ktp_profile_frame`.
- **`[KTP_PROFILE] worst_ent:` / `io:` / `unlag:` interval lines** (`sv_main.cpp`) — interval-peak worst entity, worst single `Log_Printf`/`Con_Printf` call (`sv_log.cpp`/`sys_dll.cpp` track these; log writes from entity thinks blocking on tmux-pty or qconsole.log disk backpressure are the lead suspect for the entloop spikes), and unlag estimator counters.
- **Unlag jitter-guard telemetry** (`sv_user.cpp` `SV_CalcClientTime`) — `guard_zero` counts shots where the jitter sanity check silently returned latency 0.0 (= zero lag compensation for that shot). `shadow20_zero` recomputes the guard over a fixed 20-sample window regardless of the configured `sv_unlagsamples`, quantifying what the pre-2026-06-11 fleet setting (`sv_unlagsamples 20`) was doing now that the fleet runs the engine default of 1. Context: `cl->frames[]` advances per client packet (~100/s at cmdrate 100), not per server frame — 20 samples is a ~200ms latency-smoothing window, and the guard scaling with `backtrack` meant one ping spike in 20 packets disabled compensation entirely for subsequent shots. The samples=20 rationale ("at 1000Hz, 16 samples = 16ms") was based on the per-server-frame assumption and is wrong.

### Why
Two of the three open findings from the 2026-06-11 fleet hitreg audit need data only the engine can produce: which entity think (or which I/O sink) absorbs the sporadic 50-165ms entloop stalls, and how often the old unlag config was zeroing compensation in live play. Instrumentation only; no behavior change on any path.

---

## [KTP-ReHLDS `3.22.0.924`] - 2026-05-11

**Stage C absgrid debug probe (`-absgrid_probe`)**

### Added
- **`-absgrid_probe` launch parameter** (`dedicated/src/sys_ded.cpp`, `sys_linux.cpp`) — opt-in 100µs-bucket histogram of the dedicated-server sleep loop's wakeup latency, additive to `-absgrid`. Built to measure the hrtimer-fire → thread-runs gap that kept the Stage C absolute-time grid path (`-absgrid`) pinned below its theoretical frame rate. Gated on `g_absgrid_probe` (`dedicated/src/dedicated.h:53`), which defaults false — zero overhead when the flag is absent.

Diagnostic only; no behavior change on any path a server takes without the flag.

---

## [KTP-ReHLDS `3.22.0.923`] - 2026-04-24

**Suppress KTP_OPCODE alert for HLTV `spawn` opcodes (log-noise cleanup)**

### Fixed
- **`[KTP_OPCODE]` alert no longer fires for HLTV `spawn N ...` commands** (`sv_user.cpp:1975-1998`). HLTV clients hit `WriteSpawn`'s slow-path (iterate-all-entities) inside the game DLL, taking p50=3.2ms in `gamedll` vs p50=0.06ms for real clients — a ~50× asymmetry. Root cost is in `dod_i386.so` (not KTP-controllable, same situation as the 158ms `pfnStartFrame` capture spikes). HLTV reconnects every ~20 min at match half transitions, each reconnect emitted a ~4-5ms `[KTP_OPCODE]` alert — historically this was 85% of total alert volume, pure noise that made real-client alert patterns harder to see. Fine-grained `[KTP_SPAWN]` / `[KTP_WRITESPAWN]` phase profiling still emits unchanged — only the noisy top-level alert is suppressed when `cl->proxy != 0` AND the command starts with `"spawn "`.

### Why
The underlying game-DLL cost is unavoidable for HLTV recording correctness — HLTV needs to see all entity state, so the slow path is legitimate. Filter at the alert-threshold level rather than chasing a binary-patch to `dod_i386.so`. Data captured 2026-04-24 fleet-wide: HLTV SPAWN n=7591 p50=4.818ms p95=5.776ms vs real-client SPAWN n=522 p50=1.812ms p95=5.058ms, writespawn-phase gap entirely in `gamedll` phase (p50=3.197ms HLTV vs 0.062ms real).

### Rollout
Same model as 921 + 922: not auto-staged. Committed to main; bundles with future release once 920 has soaked clean on the fleet.

---

## [KTP-ReHLDS `3.22.0.922`] - 2026-04-23

**Micro-wins from the sv_phys.cpp frame-efficiency pass**

### Fixed
- **`SV_Physics` entity-loop: hoist `gGlobalVariables.force_retouch` and `g_psvs.maxclients`** (`sv_phys.cpp:1494-1510`). The `force_retouch` check is a global float load + compare executed per entity; the field is ~always zero during normal frames (only set transiently during level transitions). Cached as a `const bool` before the loop so the branch folds to a single bool test per entity. `g_psvs.maxclients` is fixed for the server run — hoisted as a `const int`. Combined savings ~5-15ns per entity per frame. At 12 players / peak ~80 active entities mid-match, that's ~0.4-1.2µs/frame — immaterial on its own but a zero-risk cleanup that matches the `sv_timeout` hoist pattern from 3.22.0.916 and the `host_limitlocal` / `sv_failuretime` hoists from 3.22.0.919.

### What was NOT bundled
The same scan surfaced a bigger potential win: hoisting `sv_gravity.value` / `sv_friction.value` / `sv_stopspeed.value` / `sv_bounce.value` out of `SV_AddGravity`, `SV_Physics_Step`, and `SV_FlyMove` via cross-function threading or a frame-scoped global. Rough ballpark savings of 20-80ns per active entity per frame, but the change requires coordinating across 3-4 functions in the physics path — risk-to-reward not proportional for ~1-6µs/frame at peak entity count. Left as a future opportunistic TODO.

### Rollout
Same model as 921: not auto-staged. Committed to main, bundled into a future release once 920 has soaked clean on the fleet. No urgency — the savings are real but immaterial to live gameplay.

---

## [KTP-ReHLDS `3.22.0.921`] - 2026-04-23

**HPAK secondary-path hardening — 5 more `Mem_Malloc` + `Q_memset` sites guarded**

### Fixed
Follow-up to 3.22.0.920's hot-path `Mem_ZeroMalloc` / directory-alloc hardening. Audit of `hashpak.cpp` surfaced five additional sites in less-hot upload and admin-console paths that share the same bug class — `Mem_Malloc` followed by `Q_memset(p, 0, size)` that would SEGV inside glibc `memset` on OOM NULL return. All now `REHLDS_FIXES`-guarded with explicit NULL checks.

- **`HPAK_AddLump:259`** — pDiskData MD5-verification buffer. On OOM, logs and returns; caller's upload is dropped (correct failure mode — can't verify the hash).
- **`HPAK_CreatePak:816`** — same pattern as `HPAK_AddLump`. On OOM, closes the output file handle and returns (no directory entries written yet, safe to abort).
- **`HPAK_CreatePak:844`** — directory entry alloc. On OOM, closes fp and returns. Header was already written; the resulting header-only file fails `HPAK_GetDataPointer`'s `nEntries < 1` validation on next read and is treated as empty — acceptable failure mode.
- **`HPAK_Validate_f:1004`** — per-entry alloc inside the directory-iteration loop (admin `hpkval` command). On OOM, prints `skip (failed to alloc N bytes)` and `continue`s to the next entry; partial validation results are more useful than aborting the whole listing.
- **`HPAK_Extract_f:1153`** — per-entry alloc inside the extraction loop (admin `hpkextract` command). Same `continue`-on-failure pattern; partial extraction is more useful than abort.

### Why
These five sites were explicitly called out in 3.22.0.920's CHANGELOG as "not bundled — less-hot paths, alloc-size/memset-size mismatch makes safe conversion non-trivial." This release keeps the exact existing `Mem_Malloc(size+1)` / `Q_memset(p, 0, size)` behavior on the success path (preserving the intentional trailing-byte uninitialized-space pattern) and only adds explicit NULL guards on the failure path. No behavioral change for OOM-free operation.

### Why NOT bundled with 920
Scope hygiene: 920 shipped with four other changes bundled into the 3 AM ET 2026-04-24 auto-swap (KTPAMXX 2.7.13, fleet JIT activation, KTPMatchHandler 0.10.114, restart-script lockfile patch). Adding a sixth change right before activation would have made regression isolation harder if anything went wrong. 921 lands after 920 has soaked.

### Rollout
Not auto-staged. Committed to KTPReHLDS `main`; hold for a future release bundle once 920 has validated clean on the fleet (3-5 day soak). No urgency — `sv_send_logos 0` fleet-wide means the HPAK upload paths aren't exercised today.

---

## [KTP-ReHLDS `3.22.0.920`] - 2026-04-23

**HPAK defensive hardening — Mem_ZeroMalloc NULL-safety + two hot-path directory alloc guards**

### Fixed
- **`Mem_ZeroMalloc` NULL-safety** (`mem.cpp:36-44`) — stock upstream `Mem_ZeroMalloc` unconditionally calls `Q_memset(p, 0, size)` on the `malloc` result, which dereferences NULL on OOM. Changed to only memset when the alloc succeeded; returns NULL cleanly otherwise. Universal fix — benefits every caller across the engine, not just HPAK. At least one of the fleet-wide segfaults on the HPAK customization path (2026-04 NY/ATL crash clusters) plausibly lands here, since `HPAK_GetDataPointer` allocates up to ~2.3MB for the directory table (`MAX_FILE_ENTRIES=32768 × sizeof(hash_pack_entry_t)`) and under heap fragmentation the call can return NULL.
- **`HPAK_GetDataPointer` directory alloc NULL guard** (`hashpak.cpp:104-117`) — added `REHLDS_FIXES`-guarded NULL check after `Mem_ZeroMalloc`. If the alloc fails, log the entry count, close the file handle, and return FALSE before the subsequent `FS_Read(NULL, ...)` would crash. Belt-and-suspenders alongside the `Mem_ZeroMalloc` fix: now even if a future regression reintroduces the NULL-memset, callers bail cleanly.
- **`HPAK_ResourceForHash` directory alloc NULL guard** (`hashpak.cpp:666-677`) — same pattern as `HPAK_GetDataPointer`. This function uses `Mem_Malloc` (which already returns NULL on failure, unlike the old `Mem_ZeroMalloc`), but the upstream code fed the result directly into `FS_Read` without a NULL check. Both HPAK entry points in the client customization-download path now fail gracefully on OOM.

### Why
Following the 2026-04-22 `sv_send_logos "0"` hotfix, the HPAK segfault remained a latent bug with no code-level fix. A code audit of the `HPAK_ResourceForHash` / `HPAK_GetDataPointer` path (the specific sv_main.cpp:8374-8376 call chain hit by client `dlfile !MD5...` requests) surfaced the `Mem_ZeroMalloc` NULL-memset as the most plausible crash vector, with two additional unchecked-alloc sites feeding `FS_Read(NULL, ...)` as secondary failure modes. All three are now hardened.

This does not necessarily mean OOM was the actual root cause in production (the crashes were intermittent, not heap-pressure correlated). But three real SEGV-on-OOM paths were reachable from the customization hot path, all defensive, all one-line fixes, all guarded under `REHLDS_FIXES`. If the real crash site is elsewhere, the now-enabled fleet-wide core dumps will capture it on the next occurrence under `sv_send_logos 1`, and these defensive fixes can't hurt.

The `sv_send_logos "0"` hotfix stays in place fleet-wide until 920 rolls out and soaks. Toggling `sv_send_logos 1` on a single canary after deploy is the recommended way to re-exercise the HPAK path and confirm no residual crashes (or, if crashes do recur, capture a core dump at the true fault site).

### What was NOT bundled
Five more `Mem_Malloc + Q_memset(p, 0, size)` patterns in `hashpak.cpp` (lines 246, 792, 820, 980, 1129) are functionally `Mem_ZeroMalloc` with the same latent SEGV-on-OOM bug. Not fixed here because the alloc-size / memset-size mismatch (`size+1` alloc vs `size` memset in several of them) makes a safe conversion non-trivial, and the sites are in less-hot paths (upload / admin console commands) where the crash surface is much smaller. Worth a dedicated follow-up PR after 920 soaks.

---

## [KTP-ReHLDS `3.22.0.919`] - 2026-04-23

**Main-loop frame-boundary rewrite + per-frame efficiency + HPAK defensive fix + Linux receive-thread port**

### Added
- **Linux `NET_ThreadMain` port** (`net_ws.cpp`) — the Windows `-netthread` receive-pre-queue thread now has a Linux equivalent using `pthread_create` + `std::mutex`. `NET_ThreadLock`/`Unlock` honor the Linux mutex when the thread is active; `NET_StartThread` / `NET_StopThread` handle thread lifecycle portably. `NET_StopThread` uses a clean shutdown-flag + `pthread_join` (no `TerminateThread` equivalent needed on Linux). Gated behind the existing `-netthread` cmdline flag — off by default. **Mutually exclusive with `-pingboost 3`**: both drive `select()` on the same UDP fds, so `NET_StartThread` detects `-pingboost 3` at init time, logs a warning, and refuses to start the thread. No current burst-traffic pain signal on the fleet, but architecturally symmetric with Windows now.

### Added (experimental)
- **Stage C: `sys_ded.cpp` absolute-time 1ms grid path** (Linux, opt-in via `-absgrid` cmdline flag with `-pingboost 2`) — replaces the fixed `sys->Sleep(1)` call with `clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME)` against a tracked 1ms grid target. The absolute-time kernel path (`hrtimer_start_range_ns(target, 0, HRTIMER_MODE_ABS)`) programs the hrtimer expiry directly — no `now + delta` addition inside the kernel, so scheduler-entry jitter in principle can't accumulate across iterations. **But on tested kernels (6.8.0-110-lowlatency), this primitive does NOT beat the wakeup-latency floor of idle-CPU exit** — measured 643 fps with 1.53ms interframe + recurring 5ms peaks even on a SCHED_FIFO + isolcpus + nohz_full + PR_SET_TIMERSLACK=1 pinned core. The CPU spends most time idle (2.8% utilization) but the hrtimer-fire → thread-runs latency appears to average ~500µs. Likely needs `idle=poll` kernel cmdline or a custom kernel with PREEMPT_RT to reach the theoretical 999 fps. Code is retained for research — gate behind `-absgrid` to opt in; plain `-pingboost 2` keeps the proven `Sleep_Select` path (977 fps baseline, no regression). `prctl(PR_SET_TIMERSLACK, 1)` is set when `-absgrid` is active. New extern `bool g_use_abs_grid` controls the branch in `sys_ded.cpp`.

### Fixed
- **Per-frame `host_limitlocal.value` / `sv_failuretime.value` cvar reads inside the `SV_SendClientMessages` client loop** (`sv_main.cpp:5445, 5476`) — hoisted above the `for (int i = 0; i < g_psvs.maxclients; i++)` loop. Same pattern as the v3.22.0.916 `sv_timeout` hoist. These cvars only change via console command, never mid-frame; per-client dereferences were pure waste. Saves ~2 × 12 clients × 5ns ≈ 120ns per frame at full load.
- **Four sub-function `ktp_profile_frame.value` cvar reads** (`sv_main.cpp:1426, 1746, 4037, 5424`) — replaced with reads of the existing `g_ktp_profiling_enabled` global that `SV_Frame_Internal` sets once per frame (line ~8603). The global existed specifically to eliminate these per-sub-function cvar dereferences but wasn't being consumed. Forward-declared near the top of `sv_main.cpp` so the earlier call sites see the symbol.
- **Four `Cvar_VariableString("hostname")` hash-table lookups** (`sv_main.cpp:1178, 3075, 3150, 6547`) — replaced with direct `host_name.string` reads. `host_name` is a global `cvar_t` declared in `host.h`; the string-keyed lookup was a legacy pattern. Event-driven code paths (not per-frame hot), so the win is cleanup hygiene more than raw cycles — but it also removes a subtle class of bugs where a typo in the cvar name string returns `""` silently.
- **`HPAK_GetDataPointer` defensive fix** (`hashpak.cpp:117-135`) — stock code calls `FS_Read(pbuf, entry->nFileLength, 1, fp)` and `*pbuffer = pbuf` unconditionally after `Mem_Malloc` — if the allocation failed (huge `nFileLength`, low memory, corrupt `custom.hpk`), `FS_Read(NULL, …)` SEGVs the server. Added `break` in the alloc-failure branch to short-circuit before the invalid-pointer write. Dormant bug surfaced by the HPAK crash investigation following the 2026-04-22 `sv_send_logos "0"` hotfix; worth patching while we're in this area of code.

### Why
The 3.22.0.918 release established that `-pingboost 4` (never-sleep) could reach ~999 fps, but at 100% CPU per instance — a poor trade for most fleet deployments. Stage C is the alternative path: keep the sleep, but sleep *until the right moment* rather than *for a fixed duration*. `clock_nanosleep(TIMER_ABSTIME)` was the piece the earlier abs-time `Sleep_BusyWait` experiments were missing — the relative `nanosleep()` primitive had a HZ-tick edge case on the lowlatency kernel that caused multi-ms overshoots on short sleeps. The absolute-time primitive bypasses that entirely by handing the kernel a literal expiry ktime, not a duration to add. Combined with the `Host_FilterTime` 1ns tolerance already in 918 and the zero timerslack, `-pingboost 2` instances now match the `-pingboost 4` fps ceiling.

Supporting wins (cvar hoists, `g_ktp_profiling_enabled` use, direct `host_name.string`) are surgical per-frame cleanups in the same release. The HPAK defensive fix is an opportunistic dormant-bug patch.

---

## [KTP-ReHLDS `3.22.0.918`] - 2026-04-22

**Main-thread offload + new never-sleep pingboost mode**

### Added
- **`-pingboost 4` (never-sleep mode)** — `Sys_Sleep` becomes a no-op; the main loop spins and `Host_FilterTime` rate-gates frame execution. Reaches true ~999 fps at `sys_ticrate 1000` (vs the ~977 ceiling of pingboost 2) at the cost of 100% CPU per instance. Opt-in only via cmdline. Requires exclusive CPU availability (isolcpus + SCHED_FIFO or dedicated VPS); do NOT enable on shared-CPU hosts. Existing `-pingboost 2` stays as the recommended default — it's 977 fps at ~1-3% CPU, which is the better trade for most deployments.

### Changed
- **Steam 5s-timer "refresh server details" moved to background thread** (`sv_steam3.cpp` — `SteamRefresh_Enqueue` / `SteamRefresh_ProcessIfPending`). The 5s block in `CSteam3Server::RunFrame` that called `SetMaxPlayerCount` / `SetBotPlayerCount` / `SetServerName` / `SetMapName` / `SetPasswordProtected` / `SetGameDescription` / `SetGameTags` / per-client `BUpdateUserData` inline on the game frame caused the residual post-3.22.0.913 `steam=3-6ms` spikes that were ~26% of fleet `[KTP_SPIKE]` volume. Main thread now snapshots the needed state (~20µs of cheap reads) and flips an atomic flag; the existing Steam background thread picks up the snapshot within its 50ms poll cycle and publishes to the Steam API off the main thread. Single-slot, lock-free acquire/release handoff; drops the new snapshot if previous is still in flight (next 5s interval re-captures fresh data). NOTE: uses direct `SteamGameServer()->BUpdateUserData` even on `REHLDS_FIXES` builds to bypass the `m_Steam_GSBUpdateUserData` hookchain — plugin handlers on that hook touch main-thread-only state (AMX VM, g_psvs) and are not safe from the background thread. The two low-frequency call sites (`ProcessLogonSuccess` on connect, `NotifyOfLevelChange` on map rotation) still call `SendUpdatedServerDetails()` synchronously on the main thread so plugin hooks continue to fire at those boundaries.
- **`Con_DebugLog` persistent fd** (`sys_dll.cpp:1510`). Stock code opened/wrote/closed `qconsole.log` per log line (3 syscalls). Under `-condebug` + `mp_logecho=1` (default on KTP servers for HLStatsX tailing) that's hundreds of open/close pairs per second. Now caches the `FILE*` across calls, flushes after each write to preserve tail-reader semantics. Cache invalidates and reopens if the `file` argument changes. Also fixes a latent Windows crash bug where the original code called `_write(fd=-1, …)` if the `_open` failed.
- **ProcessConsoleInput rate-limit** (`sys_ded.cpp:155-178`). Stock main loop called `ProcessConsoleInput()` every iteration (→ `kbhit()` → `select()` on stdin). At 100k+ iter/sec in `-pingboost 4` this was 57% kernel time from the syscall alone. Now rate-limited to 50ms cadence (20 polls/sec) via `CLOCK_MONOTONIC`. Admin console input latency is unchanged in practice (imperceptible for human typing); for traditional pingboost modes (0-3) there's no observable impact since they already slept 1ms+ between iterations. Post-fix: pingboost 4 CPU split went from 43% usr / 57% sys → 99.67% usr / 0.33% sys (~172× reduction in syscall load).

### Fixed
- **`Host_FilterTime` float-precision boundary** (`host.cpp:699`). Check is now `(1.0/fps) - 1e-9 > realtime - oldrealtime` instead of `1.0/fps > realtime - oldrealtime`. When a precise-sleep mode lands delta at exactly `1.0/fps`, IEEE 754 double comparison was non-deterministic due to accumulated float precision error in `realtime`, rejecting ~2% of frames and capping measured FPS at ~979 instead of 999 in abs-time sleep experiments. 1ns tolerance (`1e-9s`) beats the boundary reliably while remaining 1000× smaller than the double-precision ulp at 0.001, so no existing pingboost mode's fps gate behavior changes.

### Why (context)
Pre-3.22.0.918 fleet baseline at `sys_ticrate 1000` was a median of 977 fps (see resolved `Why is fleet FPS capped at ~977` TODO). Root cause: the dedicated main loop's fixed `Sleep(1)` + ~25µs of non-sleep work per iteration = ~1.025ms cycle → 977 fps. This release makes several independent improvements:
- Gives operators an opt-in escape to true ~999 fps (pingboost 4) at the cost of 100% CPU
- Removes the residual Steam-timer spikes (26% of fleet spike volume) without any fps tradeoff
- Eliminates hundreds of syscalls/sec from Con_DebugLog under normal operation
- Patches a float-precision fps-gate bug that was blocking future frame-boundary work

The Stage C main-loop frame-boundary rewrite (filed as TODO) is the path to getting to ~999 fps at baseline CPU cost. This release ships the pieces needed to support that work without shipping the rewrite itself.

---

## [KTP-ReHLDS `3.22.0.917`] - 2026-04-19

**Spike-frame phys sub-phase instrumentation**

### Added
- **`[KTP_SPIKE_PHYS]` emitted on spike frames** — `[KTP_PROFILE] phys_detail` has always reported `startframe` + `entloop` values at the periodic log interval, but those are the instantaneous globals *at log time* (whichever frame happened to run last), not the spike frame's values. On the 2026-04-17 ATL2 158ms phys spike the periodic log showed `startframe=0.001ms entloop=0.013ms` — clearly not the spike's values since the spike itself was 158ms. Now every `[KTP_SPIKE]` emission is followed by `[KTP_SPIKE_READ]` *and* a new `[KTP_SPIKE_PHYS]` line capturing the sub-phase values for the exact spike frame.
- **Paused-path sub-phases** — `SV_Physics()` is skipped when the server is paused; the paused else-branch in `SV_Frame_Internal` runs `pfnStartFrame()` + `SV_UpdatePausedHUD()` instead. Those were previously unprofiled, so a 158ms spike on a paused frame would have shown stale `startframe`/`entloop` globals from the last unpaused frame. Added `g_ktp_phys_paused_startframe` and `g_ktp_phys_paused_hud` globals, populated in the paused branch, reset each frame, and emitted alongside the SV_Physics sub-phases in `[KTP_SPIKE_PHYS]`. On any given spike at least one sub-phase pair will be zero, immediately distinguishing which path the spike hit.

### Why
The ATL2 `dod_railyard_s9d` 158ms phys-dominant spike (3-cap Town Square at 21:52:25) left the actual sub-phase breakdown unidentifiable — could have been inside `SV_Physics` or on the paused branch. This patch makes spike-frame phys breakdown visible with every spike event so the next occurrence narrows to a specific sub-phase (game-DLL `pfnStartFrame` cascade, entity physics loop, or `SV_UpdatePausedHUD`). Instrumentation only; no behavior change on non-spike frames.

---

## [KTP-ReHLDS `3.22.0.916`] - 2026-04-02

**Hot-path cvar caching**

### Changed
- **Per-frame cvar cache** — `sv_timeout.value` cached once per frame in `SV_Frame_Internal` instead of re-reading the cvar struct each frame in `SV_CheckTimeouts`. Eliminates redundant cvar dereference from the per-client timeout loop.

---

## [KTP-ReHLDS `3.22.0.915`] - 2026-04-02

**REHLDS_OPT_PEDANTIC re-enabled with wallbang-safe overrides**

### Added
- **REHLDS_OPT_PEDANTIC enabled** — Re-enables 16+ upstream ReHLDS optimizations that were previously disabled entirely due to DoD wall penetration breakage. Two wallbang-unsafe optimizations are manually overridden while all safe ones are active.

### Changed
- **Iterative BSP tree traversal** — `SV_RecursiveHullCheck`, `SV_FindTouchedLeafs`, `SV_LinkContents`, `PM_RecursiveHullCheck` converted from recursive to iterative (tail-call unrolling). Eliminates stack frame overhead on deep BSP trees without changing trace results.
- **Model name hash map** — `SV_FindModelIndex` uses O(1) hash table lookup instead of O(MAX_MODELS) linear search. At 13 clients × ~150 entities × 1000Hz = ~1.95M lookups/sec, this eliminates millions of string comparisons per second.
- **Delta JIT acceleration** — `DELTA_CheckDelta`, `DELTA_WriteDelta`, field set/unset operations use pre-compiled JIT paths for faster entity delta encoding.
- **Challenge circular buffer** — Connection challenge management uses O(1) circular index instead of O(1024) linear scan.
- **User command delta caching** — `MSG_ReadUsercmd` uses cached `g_pusercmddelta` pointer instead of `SV_LookupDelta("usercmd_t")` per frame.
- **CD key MD5 + digest caching** — `SV_WriteFullClientUpdate` sends pre-computed hash instead of recomputing MD5 per update.
- **Packet entity pre-allocation** — Frame entity storage allocated once at MAX_PACKET_ENTITIES, avoiding per-frame reallocation.
- **Point trace specialization** — `SV_Move_Point` fast path for zero-extent traces.

### Preserved (wallbang safety)
- **shouldCollide() kept in early position** — PEDANTIC moves this check after geometric tests which breaks DoD wall penetration. Overridden to always check before `BoundsIntersect`/`SV_CheckSphereIntersection` (world.cpp).
- **AddToFullPack pre-filter removed** — PEDANTIC skips entities without `modelindex` or with `EF_NODRAW` before calling game DLL. Overridden to let game DLL decide all entity visibility (sv_main.cpp).

---

## [KTP-ReHLDS `3.22.0.914`] - 2026-04-02

**Engine hot-path optimizations — lag compensation, compiler, network priority**

### Changed
- **Lag compensation once per packet instead of per cmd** — `SV_SetupMove()` and `SV_RestoreMove()` now run once per packet in `SV_ParseMove()` instead of per-usercmd in `SV_RunCmd()`. At 1000Hz with cl_cmdrate ~100, each packet contains ~10 cmds sharing the same `targettime` (computed from client latency + interp, which doesn't change between cmds). This eliminates ~90% of lag compensation overhead — 13 players' positions no longer get moved back and forth 10 times per packet.
- **Nodelta during pause limited to state transitions** — `SV_EmitPacketEntities()` was forcing full entity state (nodelta) on every frame while paused. Now only forces nodelta for 3 frames after a pause state transition, then resumes delta compression. Eliminates redundant full-state flooding at 1000Hz during paused matches.
- **Compiler: `-march=native -mtune=native`** — Replaced `-mtune=generic -msse3` with native architecture targeting. Enables SSE4.2, AVX, BMI, and other instructions available on server hardware.
- **Compiler: `-flto` (link-time optimization)** — Enables cross-translation-unit inlining for hot paths like `SV_RunCmd` → `SV_SetupMove` → entity iteration.
- **Compiler: `-fno-math-errno`** — Prevents setting errno after math library calls (sqrt, pow, etc.). Engine never checks errno; removing the store allows better optimization of math-heavy paths.
- **IPTOS_LOWDELAY always enabled** — `IP_TOS` with `IPTOS_LOWDELAY` now set on all UDP sockets unconditionally (previously required `-tos` command-line flag). Tells routers and switches to prioritize game packets. TOS failure is now non-fatal (was killing the socket on failure).
- **SV_SetupMove entity early-break** — Entity iteration in lag compensation now breaks out of the inner loop when entity number exceeds `maxclients` instead of continuing through 900+ non-player entities. Players are always entities 1 through maxclients in GoldSrc, guaranteed by entity list ordering.

---

## [KTP-ReHLDS `3.22.0.913`] - 2026-03-27

**Background Steam callback thread — eliminates 3-13ms frame spikes**

### Added
- **Background Steam thread** — `SteamGameServer_RunCallbacks()` and `GetNextOutgoingPacket()` / `NET_SendPacket()` now run on a dedicated background thread (50ms interval) instead of blocking the main game thread. Callback results are queued via a lock-free SPSC ring buffer and processed on the main thread during `RunFrame()`. The IPC pipe read (3-13ms) and outgoing packet loop (1-3ms) that previously caused frame spikes now have zero impact on game frame timing. Steam auth, VAC, and heartbeat functionality is unchanged — all game state access (SV_DropClient, client iteration) remains on the main thread via deferred Process* functions. UDP `sendto()` is atomic on Linux, safe for concurrent calls from game and Steam threads.

### Changed
- **Frag update interval increased from 1.0s to 5.0s** — `SendUpdatedServerDetails()` and per-client `BUpdateUserData()` calls reduced from every 1 second to every 5 seconds. Negligible impact on Steam scoreboard accuracy, reduces a secondary source of frame time variance.

---

## [KTP-ReHLDS `3.22.0.912`] - 2026-03-24

**Physics sub-phase profiling, per-client send profiling, profiler overhead optimization**

### Added
- **Physics sub-phase timing** — `SV_Physics` now reports `pfnStartFrame` time (AMXX plugins + game DLL) separately from the entity physics loop. New periodic log line: `[KTP_PROFILE] phys_detail: startframe=Xms entloop=Xms`. Identifies whether match-time physics overhead is from plugin hooks or engine entity simulation.
- **Per-client send timing** — `SV_SendClientMessages` now tracks the worst (slowest) client each frame. New periodic log line: `[KTP_PROFILE] send_detail: worst_client=N(name) time=Xms clients_sent=N`. Identifies whether HLTV's large signon buffer or specific player connections are the send bottleneck.

### Fixed
- **Double `Sys_FloatTime()` in SV_RunCmd boundaries** — Called `clock_gettime` twice at both prethink and pmove/postthink boundaries per cmd per player (thousands/sec with profiling on). Now captures once and reuses at both boundaries.
- **Unconditional global writes gated on profiling** — 7 read-detail globals in `SV_ReadPackets` and 3 send-detail globals in `SV_SendClientMessages` were zeroed every frame even when profiling was disabled. Now only written when profiling is active, eliminating 10,000 cache-dirtying writes/sec on production servers.
- **Cvar dereference consolidated into single global** — `ktp_profile_frame.value` was independently read in `SV_RunCmd`, `SV_ParseMove`, per-opcode dispatch, and `SV_Physics` (10,000+ reads/sec across all sites). Now set once per frame in `SV_Frame_Internal` via `g_ktp_profiling_enabled` global, eliminating all downstream cvar dereferences.
- **Per-client send cvar read hoisted outside loop** — Was reading `ktp_profile_frame.value` per client iteration (13x/frame). Now read once before the loop.
- **Gap/spike alert timestamps reused** — `Sys_FloatTime()` calls in rate limiters replaced with already-captured `ktp_t_full_start` / `ktp_t_frame_end` values.
- **Steam/frame-end profiling blocks merged** — Two back-to-back `if (ktp_profiling)` blocks with separate `Sys_FloatTime()` calls merged into one, eliminating a redundant syscall per frame.
- **Steam detail start timestamps reuse `fCurTime`** — Three `Sys_FloatTime()` calls in `Steam_RunFrame` detail profiling (frag, callback, sendpacket start points) replaced with the already-captured `fCurTime` value.

---

## [KTP-ReHLDS `3.22.0.911`] - 2026-03-24

**Profiling accuracy, pause network efficiency, rate limiter correctness**

### Fixed
- **`SetServerPause` debug log demoted to developer-only** — `Con_Printf` in `SetServerPause()` was synchronous console output on every pause/unpause transition. Changed to `Con_DPrintf` to avoid production log noise.
- **Double `Sys_FloatTime()` calls eliminated in SV_ReadPackets** — Per-packet profiling blocks called `Sys_FloatTime()` twice (once to measure, once to reset). Now reuses the captured timestamp, eliminating ~780 redundant clock reads/sec with 12 players.
- **Pause force-send limited to clients with pending data** — During temporary unpause (for chat), `send_message = TRUE` was set for ALL clients every frame at 1000Hz, bypassing rate limiting. Now only forces send when the client's reliable message buffer has data (`cursize > 0`).
- **`netchan.cleartime` fudge removed** — Replaced `realtime - 0.001` magic offset with exact `realtime` reset. Changed comparison from `>=` to `>` to match `Netchan_CanPacket` semantics cleanly.
- **Rate limiter clock source unified** — Spike and gap alert rate limiters used `realtime` while measurements used `Sys_FloatTime()`. Under load spikes `realtime` can lag, causing over-suppression. Both now use `Sys_FloatTime()` consistently.
- **Profile interval minimum corrected** — Comment said "minimum 1 second" but code fell back to 10.0 when value < 1.0. Now correctly falls back to 1.0.
- **String command rate limiter bypass scoped to current client** — During temporary unpause, rate limiter was bypassed for ALL clients. Now only bypasses for the client whose packet is being processed (`host_client`).
- **Interframe average uses dedicated frame counter** — Was dividing accumulated interframe time by total frames, but only frames with `ktp_t_interframe > 0` contributed. Now tracks a separate `g_ktp_profile_acc_interframe_count` for accurate averaging.
- **Stale read-detail globals cleared unconditionally** — `g_ktp_read_pkt_count` etc. were only written when profiling was enabled. If profiling was toggled mid-session, spike logger could print stale values. Now reset at the top of every `SV_ReadPackets()` call.
- **Engine command frametime check uses `g_ktp_temporary_unpause`** — `SV_ParseStringCommand` case 1 checked `g_psv.paused` to decide whether to save/restore `frametime`, but `g_psv.paused` is always 0 during the temporary unpause window. Now checks `g_ktp_temporary_unpause` to correctly detect paused-server frames.
- **Force-send `else if` braces added** — Misleading indentation on the `else if` branch in `SV_SendClientMessages` could cause future misreads. Added explicit braces for safety.
- **Ordering-critical comment on `SV_IsSimulating` call** — `SV_IsSimulating()` must be called before `g_psv.paused = 0` to capture the real pause state. Added `ORDERING CRITICAL` comment to prevent accidental reordering.

---

## [KTP-ReHLDS `3.22.0.910`] - 2026-03-19
- Raised `sv_unlagsamples` cap from 16 to 64 (full `SV_UPDATE_BACKUP` frame buffer). At 1000Hz tickrate, the old cap of 16 only covered 16ms of ping history — insufficient for meaningful smoothing. Now allows up to 64ms averaging window, tunable via cvar without engine rebuilds.
- Scaled jitter detection window in `SV_CalcClientTime()` to match the averaging window. The hardcoded 4-frame min/max check (4ms at 1000Hz) was too narrow, causing the 200ms jitter safety valve to trigger on normal ping variance. Now uses the same window as `sv_unlagsamples`.

---

## [KTP-ReHLDS `3.22.0.909`] - 2026-03-13
- Added `[KTP_SPAWN]` sub-phase profiling to `SV_Spawn_f_internal` — breaks down spawn time into: signon copy, WriteSpawn, voice codec, fragment creation, fragment send. Includes `hltv=` flag and signon buffer size.
- Added `[KTP_WRITESPAWN]` sub-phase profiling to `SV_WriteSpawn` — breaks down into: game DLL init (`pfnClientPutInServer`), client update loop (`SV_FullClientUpdate`), lightstyles + client data, finalization. Both log lines fire when total > 1ms, controlled by `ktp_profile_frame` cvar.

---

## [KTP-ReHLDS `3.22.0.908`] - 2026-03-11
- Added command string to `[KTP_OPCODE]` log for `clc_stringcmd` opcodes — logs the actual command (e.g., `fullupdate`, `status`) when processing takes >1ms, enabling diagnosis of 80-169ms stalls

---

## [KTP-ReHLDS `3.22.0.904+`] - 2026-02

**Full Frame Profiling, Netcode Limits, CPU-Time Instrumentation**

### Added

#### 6-Phase Frame Profiling System
- **`ktp_profile_frame`** - Enable/disable frame time profiling (0/1)
- **`ktp_profile_interval`** - Seconds between summary logs (default: 10)
- **`ktp_profile_spike_threshold`** - Immediate `[KTP_SPIKE]` alert when any frame exceeds N ms (0 = disabled)
- **`ktp_profile_steam_detail`** - Granular `[KTP_PROFILE_STEAM]` sub-timing when Steam_RunFrame > 1ms

**Summary output (every N seconds):**
```
[KTP_PROFILE] frames=9823 fps=982.3 edicts_max=156
[KTP_PROFILE] avg: read=0.120ms phys=0.450ms misc1=0.005ms send=0.080ms post=0.003ms steam=0.010ms full=0.680ms
[KTP_PROFILE] peak: read=0.450ms phys=1.200ms misc1=0.020ms send=0.300ms post=0.010ms steam=0.050ms full=2.100ms
[KTP_PROFILE] gap=0.012ms (full - sum of phases)
```

**Spike alert output (immediate, rate-limited to 1/sec):**
```
[KTP_SPIKE] full=12.340ms read=0.150ms phys=0.500ms misc1=0.010ms send=0.100ms post=0.005ms steam=11.500ms gap=0.075ms
[KTP_SPIKE_READ] pkts=5(cl=3,conn=1,frag=2) recv=0.010ms proc=3.200ms worst=2.800ms
```

**Steam detail output (when ktp_profile_steam_detail=1, only when >1ms):**
```
[KTP_PROFILE_STEAM] callbacks=5.200ms sendpackets=0.030ms fragupdate=0.100ms
```

**Phases tracked:**
- `read` - SV_CheckCmdTimes() + SV_ReadPackets() (network input)
- `phys` - Pause logic + SV_Physics() (game simulation)
- `misc1` - SV_RequestMissingResourcesFromClients() + SV_CheckTimeouts()
- `send` - SV_SendClientMessages() (network output)
- `post` - Pause restore + SV_CheckMapDifferences() + SV_GatherStatistics()
- `steam` - Steam_RunFrame() (callbacks, packet send, frag updates)
- `full` - Wall clock for entire SV_Frame_Internal()
- `gap` - `full` minus sum of all phases (unmeasured overhead)

#### SV_ReadPackets Detail Profiling
Per-packet timing inside the read loop: recv vs process time, packet type counts (client/connectionless/fragment), worst single packet time. Results stored per-frame, logged on spike alerts.

#### SV_ParseMove / SV_RunCmd Sub-Phase Instrumentation
- `[KTP_PARSEMOVE]` logged when any client's ParseMove > 1ms, with CPU-time breakdown:
  - `setup` - viewangles, cmd decompression, time base
  - `runcmd` - total SV_RunCmd phase, broken into:
    - `prethink` - pfnCmdStart + PreThink + Think
    - `pmove` - player movement setup + pfnPM_Move + movevars sync
    - `postthink` - result copyback + touches + PostThink + CmdEnd
  - `cpu` - CLOCK_THREAD_CPUTIME_ID (distinguishes CPU work from OS scheduling stalls)

#### Per-Opcode Client Message Timing
- `[KTP_OPCODE]` logged when any client opcode handler > 1ms (clc_move, clc_stringcmd, etc.)

#### Sys_ThreadCpuTime()
- New function using `CLOCK_THREAD_CPUTIME_ID` for CPU-only timing (excludes kernel descheduling)
- Falls back to `Sys_FloatTime()` on Windows

### Changed

#### Rate Limits Raised
- **MAX_RATE** raised 100,000 → 1,000,000 (net.h) — allows `rate 1000000` for LAN/high-bandwidth clients
- **HLTV MAX_PROXY_RATE** raised 100,000 → 1,000,000 (Proxy.h)
- **HLTV MAX_PROXY_UPDATERATE** raised 100 → 200 (Proxy.h)
- **HLTV interp buffer** reduced from 50ms to 15ms (Proxy.cpp: `ex_interp` formula changed from `+0.05f` to `+0.015f`)

### Fixed

#### Host_FilterTime FPS Precision
- **Original:** `1.0f / (fps + 1.0f)` — at sys_ticrate 1000, capped at ~999 fps
- **Fixed:** `1.0 / fps` — allows true 1000 fps at sys_ticrate 1000
- Changed `fps` variable from `float` to `double` for precision consistency

### Compatibility Notes

- **No API changes** - backwards compatible with existing plugins
- **Production safe** - profiling overhead negligible when cvars disabled

---

## [KTP-ReHLDS `3.22.0.903-dev+m`] - 2026-01

**Silent Pause Mode** - Hide client pause overlay while maintaining custom HUD functionality.

### Added

#### New Cvar: ktp_silent_pause
- **`ktp_silent_pause`** - Controls whether clients receive `svc_setpause` messages
  - `0` (default): Normal behavior - clients receive pause notification and show overlay
  - `1`: Silent mode - server is paused but clients don't receive `svc_setpause`
  - Prevents the blocky "PAUSED" client overlay from appearing
  - Custom HUD updates via `RH_SV_UpdatePausedHUD` still work normally
  - Physics remain frozen server-side

#### New Function: SV_BroadcastPauseState()
- Centralized function for broadcasting pause state to clients
- Respects `ktp_silent_pause` cvar setting
- Used by all pause-related functions:
  - `SetServerPause()` (ReAPI native)
  - `Host_TogglePause_f()` (pause command)
  - `Host_Pause_f()` (setpause command)
  - `Host_Unpause_f()` (unpause command)

### Technical Details

```cpp
// Silent pause prevents svc_setpause broadcast to clients
extern cvar_t ktp_silent_pause;

void SV_BroadcastPauseState(qboolean paused) {
    if (ktp_silent_pause.value != 0.0f) {
        // Skip broadcast - clients won't see pause overlay
        return;
    }
    // Normal broadcast to all connected clients
}
```

### Use Case

- KTPMatchHandler sets `ktp_silent_pause 1` before pausing
- Server physics freeze, game is paused
- Clients do NOT receive `svc_setpause` message
- No blocky "PAUSED" overlay appears on client screens
- Custom HUD countdown (via `RH_SV_UpdatePausedHUD`) displays instead
- Professional pause experience for competitive matches

### Compatibility Notes

- **Requires KTPMatchHandler 0.10.65+** for automatic silent pause integration
- **Backwards compatible** - default behavior unchanged (`ktp_silent_pause 0`)
- Works with existing `RH_SV_UpdatePausedHUD` hook

---

## [KTP-ReHLDS `3.21.0.902-dev+m`] - 2026-01

**Hostname Broadcast Infrastructure** - Cvar hook for hostname changes with optional client broadcast.

### Added

#### New Cvar Hook: hostname
- **`hostname_hook`** - Cvar hook triggered when `hostname` cvar changes
  - Always updates serverinfo string (visible to new connections)
  - Optional client broadcast via `ktp_hostname_broadcast` cvar
  - Enables plugins to update server name dynamically

#### New Cvar: ktp_hostname_broadcast
- **`ktp_hostname_broadcast`** - Controls hostname change broadcast behavior
  - `0` (default): Only update serverinfo, no client broadcast (safe)
  - `1`: Broadcast `svc_serverinfo` to all connected clients (updates scoreboard)
  - Auto-resets to 0 after broadcast (one-shot mode)

### Technical Details

```cpp
// hostname cvar hook registered in Host_InitLocal()
Cvar_HookVariable(host_name.name, &hostname_hook);

// Callback updates serverinfo and optionally broadcasts
void hostname_hook_callback(cvar_t *cvar) {
    Info_SetValueForKey(Info_Serverinfo(), "hostname", cvar->string, MAX_INFO_STRING);

    if (ktp_hostname_broadcast.value == 1.0f) {
        // Send SV_SendServerinfo to all connected clients
        // Auto-disable after broadcast
    }
}
```

### Known Limitations

- **Broadcast causes client reinitialization** - `SV_SendServerinfo` triggers full client reinit (respawn + MOTD + team/class menus)
- **NOT RECOMMENDED for mid-match use** - Client disruption makes this unsuitable for live matches
- **Use cases**: Practice mode, empty server, between matches
- **Workaround**: Hostname changes without broadcast only visible to new connections and on map change

### Compatibility Notes

- **Safe by default** - `ktp_hostname_broadcast 0` causes no disruption
- **AMXX plugin control** - Set `ktp_hostname_broadcast 1` only when safe (e.g., practice mode)

---

## [KTP-ReHLDS `3.20.0.896-dev+m`] - 2026-01

**Map Change Interception & RCON Audit Hooks** - Console changelevel and RCON command hookchains.

### Added

#### New Hookchain: Host_Changelevel_f
- **`Host_Changelevel_f`** - Console changelevel command interception
  - Called when `changelevel` command is executed (including `server_cmd("changelevel ...")`)
  - Parameters: `map` (target map name), `startspot` (landmark, usually empty)
  - Return `HC_SUPERCEDE` to cancel the map change
  - Used by KTPMatchHandler for:
    - Overtime continuation (stay on same map instead of rotating)
    - Match state persistence across map changes
    - Score carryover between halves

#### New Hookchain: SV_Rcon
- **`SV_Rcon`** - RCON command audit logging
  - Called when an RCON command is received by the server
  - Parameters: `command` (string), `from_ip` (string), `is_valid` (bool)
  - Enables security logging of all RCON attempts with source IP
  - Used by KTPAdminAudit for comprehensive RCON audit trails
  - Captures both successful and failed authentication attempts

### Technical Details

```cpp
// Host_Changelevel_f split into hookchain pattern
void Host_Changelevel_f_internal(const char *map, const char *startspot);

void Host_Changelevel_f(void) {
    // ... validation and argument parsing ...
    g_RehldsHookchains.m_Host_Changelevel_f.callChain(
        Host_Changelevel_f_internal, _level, startspot);
}

// SV_Rcon hookchain for audit logging
void SV_Rcon_internal(const char *command, const char *from_ip, bool is_valid);
```

### Compatibility Notes

- **Requires KTP-ReAPI 5.29.0.362-ktp+** for hook exposure
- **Used by KTPMatchHandler 0.10.30+** for OT map handling
- **Used by KTPAdminAudit 2.2.0+** for RCON audit logging

---

## [KTP-ReHLDS `3.19.0.895-dev+m`] - 2025-12-21

**Admin Command Blocking & Pause System Improvements** - Secure kick/ban enforcement and network stability.

### Added

#### Blocked Console Kick/Ban Commands
All kick and ban console commands now blocked at engine level for audit trail enforcement:

- **`Host_Kick_f`** - `kick` command blocked, directs to `.kick` in-game
- **`SV_BanId_f`** - `banid` command blocked, directs to `.ban` in-game
- **`SV_RemoveId_f`** - `removeid` command blocked
- **`SV_AddIP_f`** - `addip` command blocked, directs to `.ban` in-game
- **`SV_RemoveIP_f`** - `removeip` command blocked

**Purpose:**
- Prevents untraceable RCON/console kicks and bans
- Forces all player removals through KTPAdminAudit plugin
- Ensures full audit trail with admin name, SteamID, and timestamp
- Logs all blocked attempts for security review

**Console Output:**
```
Kick command disabled. Use .kick in-game (requires admin flag).
Blocked kick attempt: kick #123
```

### Fixed

#### Force Nodelta During Pause
- **`SV_EmitPacketEntities`** now forces `sv_packet_nodelta` when `g_ktp_temporary_unpause` is active
- **Issue:** During pause, delta sequences become stale causing `cl_flushentitypacket` warnings on clients
- **Fix:** Use nodelta packet type during temporary unpause frames
- **Result:** Cleaner network handling, no client-side warnings during pause HUD updates

#### Pause State Restoration Logic
- **`SV_Frame_Internal`** improved pause state restoration
- **Issue:** Plugin pause state changes during frame could conflict with restoration logic
- **Fix:** Check `g_ktp_temporary_unpause` flag when deciding to restore; if plugin cleared it, pause change was intentional
- **Result:** Plugins can now reliably change pause state without race conditions

### Technical Details

```cpp
// SV_EmitPacketEntities - Force nodelta during pause
sv_delta_t deltaType;
if (client->delta_sequence == -1 || g_ktp_temporary_unpause) {
    deltaType = sv_packet_nodelta;
} else {
    deltaType = sv_packet_delta;
}

// SV_Frame_Internal - Improved restoration logic
if (shouldRestorePause && g_ktp_temporary_unpause) {
    g_psv.paused = wasPaused;
}
g_ktp_temporary_unpause = 0;  // Always clear at frame end
```

### Compatibility Notes

- **Requires KTPAMXX 2.6.0+** with `ktp_drop_client` native for kick functionality
- **Requires KTPAdminAudit 2.1.0+** for menu-based kick/ban
- **Backwards compatible** with existing plugins

---

## [KTP-ReHLDS `3.18.0.894-dev+m`] - 2025-12-16

**DODX Extension Mode Support** - PlayerPreThink hookchain for stats tracking.

### Added

#### New Hookchain for DODX Extension Mode
- **`SV_PlayerRunPreThink`** - PlayerPreThink engine hook
  - Enables DODX `FN_PlayerPreThink_Post` functionality in extension mode
  - Called every frame for each connected player before player think
  - Used by DODX for stats tracking loop, shot detection, and player initialization
  - Parameters: `edict_t *player, float time`

### Technical Details

#### Hook Chain Addition to `IRehldsHookchains`
```cpp
virtual IRehldsHookRegistry_SV_PlayerRunPreThink* SV_PlayerRunPreThink() = 0;
```

#### Implementation
- `SV_PlayerRunPreThink()` split into internal function and hookchain wrapper
- Original engine logic preserved in `SV_PlayerRunPreThink_internal()`
- Hookchain called in wrapper, allowing modules to intercept before/after

### Compatibility Notes

- **Requires KTPAMXX 2.4.0+** for full DODX extension mode support
- **Backwards compatible** with existing extensions
- **API version unchanged** - existing extensions work without recompilation

---

## [KTP-ReHLDS `3.17.0.893-dev+m`] - 2025-12-08

**Extension Mode Support** - Additional API hooks for KTPAMXX and DODX compatibility.

### Added

#### New Hookchains for Extension Mode
- **`AlertMessage`** - Engine log message hook
  - Enables `register_logevent` functionality in extension mode
  - Intercepts all engine AlertMessage calls with formatted output
  - Parameters: `ALERT_TYPE atype, const char *szOut`

- **`PF_TraceLine`** - Engine TraceLine hook
  - Enables DODX `TraceLine_Post` functionality in extension mode
  - Called for all `PF_traceline_DLL` calls with full TraceResult
  - Parameters: `const float *v1, const float *v2, int fNoMonsters, edict_t *pentToSkip, TraceResult *ptr`

- **`PF_SetClientKeyValue`** - Client key/value hook
  - Enables DODX `SetClientKeyValue` functionality in extension mode
  - Called when client userinfo key/value pairs are modified
  - Parameters: `int clientIndex, char *infobuffer, const char *key, const char *value`

### Technical Details

#### Hook Chain Additions to `IRehldsHookchains`
```cpp
virtual IRehldsHookRegistry_AlertMessage* AlertMessage() = 0;
virtual IRehldsHookRegistry_PF_TraceLine* PF_TraceLine() = 0;
virtual IRehldsHookRegistry_PF_SetClientKeyValue* PF_SetClientKeyValue() = 0;
```

### Compatibility Notes

- **Requires KTPAMXX 2.1.0+** for extension mode features
- **Backwards compatible** with standard ReAPI/AMXX plugins
- **API version unchanged** - existing extensions work without recompilation

---

## [KTP-ReHLDS `3.16.0.892-dev+m`] - 2025-12-06

**Extension Mode Support** - Major API additions for KTPAMXX extension mode compatibility.

### Added

#### New Hookchains for Extension Mode
- **`SV_ClientCommand`** - Client command processing hook
  - Enables `register_clcmd`, menu systems, and `client_command` forward in extension mode
  - Called when clients send commands (chat, menuselect, etc.)
  - Allows KTPAMXX to process chat commands (`/start`, `.start`) and menu selections

- **`SV_InactivateClients`** - Map change deactivation hook
  - Called at the START of map change sequence (before clients are inactivated)
  - Enables KTPAMXX to fire `plugin_end` and `client_disconnect` forwards during map change
  - Critical for proper plugin cleanup during map transitions

- **`SV_ClientUserInfoChanged`** - Client info change hook
  - Called when client userinfo is modified
  - Enables `client_infochanged` forward in extension mode

- **`PF_RegUserMsg_I`** - User message registration hook
  - Allows intercepting message ID registration
  - Used by KTPAMXX to capture message IDs for HUD drawing

- **`PF_changelevel_I`** - Server changelevel hook
  - Called when server changes level
  - Enables `server_changelevel` forward

- **`PF_setmodel_I`** - Entity setmodel hook
  - Called when entity model is set
  - Enables entity model tracking

### Fixed

- **`RegUserMsg_internal` now searches both message lists**
  - **Issue**: Looking up existing message IDs via `REG_USER_MSG` created duplicates with IDs 130+
  - **Problem**: `RegUserMsg_internal` only searched `sv_gpUserMsgs` (messages already sent to clients)
  - **Fix**: Now also searches `sv_gpNewUserMsgs` (newly registered messages not yet sent)
  - **Result**: KTPAMXX can correctly look up message IDs like `TextMsg`, `SayText`, etc. without creating duplicates

### Technical Details

#### Hook Chain Additions to `IRehldsHookchains`
```cpp
virtual IRehldsHookRegistry_PF_changelevel_I* PF_changelevel_I() = 0;
virtual IRehldsHookRegistry_PF_setmodel_I* PF_setmodel_I() = 0;
virtual IRehldsHookRegistry_SV_ClientUserInfoChanged* SV_ClientUserInfoChanged() = 0;
virtual IRehldsHookRegistry_PF_RegUserMsg_I* PF_RegUserMsg_I() = 0;
virtual IRehldsHookRegistry_SV_ClientCommand* SV_ClientCommand() = 0;
virtual IRehldsHookRegistry_SV_InactivateClients* SV_InactivateClients() = 0;
```

#### Map Change Sequence Support
The `SV_InactivateClients` hook enables KTPAMXX to handle map changes properly:
1. `SV_InactivateClients()` → KTPAMXX fires `plugin_end`, `client_disconnect`
2. `SV_ServerShutdown()` → Server shuts down
3. `SV_SpawnServer()` → New map loads
4. `SV_ActivateServer()` → KTPAMXX fires `plugin_init`, `plugin_cfg`
5. `SV_Spawn_f()` → Clients reconnect, KTPAMXX fires `client_connect`, `client_putinserver`

### Compatibility Notes

- **Requires KTPAMXX 2.1.0+** for extension mode features
- **Backwards compatible** with standard ReAPI/AMXX plugins
- **API version unchanged** - existing extensions work without recompilation

---

## [KTP-ReHLDS `3.15.0.891-dev+m`] - 2025-12-02

**Bug Fix Release** - Critical stability and reliability improvements to pause system.

### Fixed
- **[CRITICAL] Race condition in pause state management** (`sv_main.cpp:8140-8180`)
  - **Issue**: Mid-frame race condition when plugin calls `SetServerPause()` from another thread
  - **Problem**: Checking `g_ktp_temporary_unpause` flag AFTER frame processing allowed plugins to modify it between setting and checking, causing pause state corruption
  - **Fix**: Store pause restore decision (`shouldRestorePause`) at frame start before any processing
  - **Impact**: Prevents pause state corruption where game stays unpaused when it should be paused
  - **Result**: Thread-safe pause state restoration

- **[CRITICAL] Network message flooding during pause** (`sv_main.cpp:5236-5243`)
  - **Issue**: Temporary unpause bypassed message timing checks entirely, flooding clients
  - **Problem**: Old logic sent messages EVERY frame during pause (60-100 Hz), overwhelming clients at high tick rates
  - **Fix**: Respect normal message timing even during temporary unpause while still allowing messages through
  - **Impact**: Prevents client message buffer overflow and network congestion
  - **Result**: Controlled message flow during pause without flooding

### Changed
- **Version number consistency**: Added `VERSION_BUILD 888` to `version.h`
  - Now matches CHANGELOG version format: `3.15.0.888-dev+m`

### Documentation
- Updated README.md version references from `3.14-ktp` to `3.15.0.888-dev+m`
- Verified all implemented functionality is documented in README

### Build Status
- ✅ **Windows**: MSBuild (Visual Studio 2022) - 3/3 components successful
- ✅ **Linux**: GCC 13.3.0 via WSL - All components successful (100%)
- ✅ **0 errors, minor warnings only**

### Technical Notes
- Race condition fix uses local variable to capture restore decision before frame processing
- Network throttle fix changes from bypass (`if (flag) send`) to controlled allow (`if (flag OR timing) send`)
- Both fixes maintain backward compatibility with existing plugin behavior

---

## [KTP-ReHLDS `3.15.0.888-dev+m`] - 2025-11-22

**KTP-ReHLDS** is a custom fork of ReHLDS with enhanced pause functionality for competitive gameplay.

### Added
- **Chat During Pause**: Partial chat functionality while game is paused
  - Engine rate limiting bypassed during temporary unpause frames
  - Commands processed correctly (e.g., `/cancel` works during pause)
  - First chat message displays to clients
  - **Known Limitation**: Subsequent chat messages blocked by DoD game DLL flood protection
    - Only first message per pause works for client "say" commands
    - RCON messages work normally as workaround
- **HUD Updates During Pause**: `RH_SV_UpdatePausedHUD` hook called every frame
  - Enables real-time countdown timers (MM:SS format)
  - Live pause info updates (extensions, commands, budget)
  - Auto-warnings at 30s and 10s remaining
- **Temporary Unpause System**: Frame-by-frame pause state manipulation
  - `g_ktp_temporary_unpause` flag distinguishes temporary vs permanent unpause
  - `g_psv.paused` temporarily cleared for chat/command processing
  - Physics remain frozen (`SV_Physics()` skipped when `shouldSimulate == FALSE`)
  - Game time (`g_psv.time`) remains frozen - match timer unaffected
  - Network messages sent/received normally during pause
  - State restored after `SV_SendClientMessages()` completes

### Fixed
- **ReHLDS String Command Rate Limiter**: Bypassed during temporary unpause
  - Issue: Rate limiter used `realtime` which continues during pause, causing false positives
  - Fix: Skip `g_StringCommandsRateLimiter.StringCommandIssued()` when `g_ktp_temporary_unpause == 1`
  - Result: Commands no longer blocked by engine rate limiting during pause

### Technical Details
- `realtime` continues advancing during pause (network timing)
- `g_psv.time` frozen during pause (game simulation time)
- `host_frametime` set to 0 during pause (physics freeze)
- `shouldSimulate` checked BEFORE pause manipulation (correct freeze behavior)
- Compatible with `pausable 0` (ReAPI native pause control)

### Repository
- **GitHub**: https://github.com/afraznein/KTP-ReHLDS
- **Based on**: ReHLDS 3.14.0.857 (upstream)

---

## [`3.14.0.857`](https://github.com/rehlds/rehlds/releases/tag/3.14.0.857) - 2025-03-27

### Added
- Added cvarhook from latest HLDS build. Making `mapcyclefile`/`sv_cheats` work in realtime (resolve #868) by @s1lentq in https://github.com/rehlds/ReHLDS/commit/6f031901cfa85d86c6028086bc9335db1e867a03
- Added forgotten CVar `sys_timescale` by @s1lentq  
- Add support cheats commands: `god`, `notarget`, `noclip` by @s1lentq (https://github.com/rehlds/ReHLDS/commit/7fcec97af4c6598ab6a65d60cf424b7775a11729);
- engine: add `sv_allow_autoaim` cvar for `HL25` DLL compatibility by @a1batross in #1000;
- Added new CVar: `r_cachestudio` by @s1lentq in https://github.com/rehlds/ReHLDS/commit/0af97d98bbe31af26395ba616d4be6a089f691b6;
- Implement commands `rcon_adduser`, `rcon_deluser`, `rcon_users` to allow use RCON only by known user IPs (Resolves https://github.com/rehlds/ReHLDS/pull/796)
SV_Rcon: Minor refactoring by @s1lentq in https://github.com/rehlds/ReHLDS/commit/62407e0dd63542f0da8438ebb22b33d3bcab3b9d;
- Implemented optional CVar `sv_tags` for sets a string defining the "gametags" for this server to allows users/scripts to filter in the matchmaking/server-browser interfaces based on the value by @s1lentq in https://github.com/rehlds/ReHLDS/commit/76cbd2c14025b3e54bc14b8fcfe17ce5fa273195;
- Add `SV_SendResources` hook by @ShadowsAdi in #1024;
- Implement API interface game message manager by @s1lentq in https://github.com/rehlds/ReHLDS/commit/c9f9bbfff98cdb6e8ca45b9ab626f40d0c7bb22b;
- CalcSurfaceExtents: MAX_SURFACE_TEXTURE_SIZE limit increased from 256 to 512 by @s1lentq in https://github.com/rehlds/ReHLDS/commit/b29740c19e8cfe7a1ee0605cadccd05b35e8678e;
- Added new CVars for improved handling of decompression failures by @s1lentq in https://github.com/rehlds/ReHLDS/commit/64c684af4a8e6030b9e06a59a774d6efd92db352;
- Added codesign and resources by @stamepicmorg in https://github.com/rehlds/ReHLDS/pull/1069;


### Fixed
- Fixed reversing mistake, missing checking string for null by @s1lentq in https://github.com/rehlds/ReHLDS/commit/2ba27d409c364d12c01b6b72813ac4b991a6e224;
- Host_Motd_f: Fixed viewing motd when motdfile is not specified by @s1lentq in https://github.com/rehlds/ReHLDS/commit/de3679f0391f1452532c820f07a8c4042b1c4281;
- FIX: Don't exec config file when exceed limit text buffer by @s1lentq in https://github.com/rehlds/ReHLDS/commit/32857e77859789275daeb353a278cd6632c2b6bf;
- Prevent crash `Cache_UnlinkLRU: NULL link` on client-side if aiment with sprite model will be to render as a studio model by @s1lentq in https://github.com/rehlds/ReHLDS/commit/5002ff9abe86e9573952e2dc45ec9229d0044a3b;
- RCON: Fixes redirect print and minor refactoring by @s1lentq in https://github.com/rehlds/ReHLDS/commit/41c5186b2c8c00f49101ed2c5d81a47cf79449c4;
- Host_Status_f: Fixed incorrect player index to output by @s1lentq in https://github.com/rehlds/ReHLDS/commit/9b0dbe8dd2ced5f0ead251116f5b9ebd61f6d6a4;
- MSG_WriteBitAngle: Cap the precision check from 32 to 22 to avoid overflow issues when representing angles with more than 22 bits because the multiply by 'shift' may result in overflow by @s1lentq in https://github.com/rehlds/ReHLDS/commit/63fde229c98f7e1bb8f7ea9b8358027414ed26ac;
- Fix reversing mistake in `TEX_InitFromWad` (Don't add file handle before check) by @s1lentq in https://github.com/rehlds/ReHLDS/commit/a7b60451f33e076ba04e4ae38312c2f691540a2d
- Fix crash when the entity with aiment doesn't have a model by @s1lentq in https://github.com/rehlds/ReHLDS/commit/498d7e0d18060f53a65286fcbf91e772f42c5611;
- SV_WriteEntitiesToClient: Reset movetype if the aiment index is invalid by @s1lentq in https://github.com/rehlds/ReHLDS/commit/58391b6ee5e5faefcf84349443a2a36066ed8246;
- SV_ParseResourceList: Do not uploading according to `sv_allowupload` CVar by @s1lentq in https://github.com/rehlds/ReHLDS/commit/59ed3f6867b1b3cba69cd7650887841da8e76d42;
- Do not send customizations list on duplicate or missing resource by @s1lentq in https://github.com/rehlds/ReHLDS/commit/f26ad71aba6a596602245c64af71cd196196859f;
- Do not propagate custom logos according to sv_send_logos cvar by @s1lentq in https://github.com/rehlds/ReHLDS/commit/ec47e4d97834c35f8667684f15a372c85505ce55;
- Draw_ValidateCustomLogo: Fixed incorrect offset to palette size by @s1lentq in https://github.com/rehlds/ReHLDS/commit/3c282b435c7d0508d72104d26a0c9171f7feea71;
- Netchan_CreateFileFragments: Fixed a hang connection on verifying resource stage, when precached file exists but is absolutely empty by @s1lentq in https://github.com/rehlds/ReHLDS/commit/61ee4f926938b1894bedfd9f139d45db48d89903;
- Implemented reduction of impact caused by zip-bomb exploit by @s1lentq in https://github.com/rehlds/ReHLDS/pull/994;
- Improved behavior of `sv_filterban 0`. Fixes https://github.com/rehlds/ReHLDS/issues/1027 by @s1lentq in https://github.com/rehlds/ReHLDS/commit/693b51c8839847270048be40b62fb1d37f9954ae;
- Fixed GCC compilation warnings/errors. Fixes https://github.com/rehlds/ReHLDS/issues/1032 by @s1lentq in https://github.com/rehlds/ReHLDS/commit/9c1e84328ebcdb47ea83c157dd8c7e493dda28a6;
- [HLTV]: Fix reverse-engineering mistake in `ObjectDictionary::RemoveIndex` by @s1lentq in https://github.com/rehlds/ReHLDS/commit/ed954a710fb0888328db1bd9b2c916cf9fc63062;
- [HLTV]: Fix reverse-engineering mistake in `World::WritePacketEntities` by @s1lentq in https://github.com/rehlds/ReHLDS/commit/c8308a2c60d34e4f735b3404f86701109e85f73b;
- fix setting ucmd in `sv_user.cpp` related to https://github.com/rehlds/ReHLDS/issues/1041 by @overl4y in https://github.com/rehlds/ReHLDS/pull/1042;
- SV_ProcessFile: Ignore customization file uploads if upload is disabled by @s1lentq in https://github.com/rehlds/ReHLDS/commit/fe184a82e0a361b9e8bd1625ca93fac948467be1;
- CI Workflow Improvements and Fixes by @SergeyShorokhov in #1056;
- Improved movevars sync logic for clients, allowing independent sync of movement props for each client, regardless of global movevars by @s1lentq in https://github.com/rehlds/ReHLDS/commit/df862d9bb6069084ee17b23135152c57b748e40e;
- FIX: potential crash in `PrecacheModelSounds` by @s1lentq in https://github.com/rehlds/ReHLDS/commit/18b173d5c6715eaf052a979984622f867661cd7b;
- FIX: crash due fakeclient by @s1lentq in https://github.com/rehlds/ReHLDS/commit/e54adb089c816425bac43c7eaf6fc5b898401fb4;
- Netchan_CopyFileFragments: fix typo by @s1lentq in https://github.com/rehlds/ReHLDS/commit/1a684077109023f86cfe9b70d6a1bba92a35c5f6;


### Changed
- Improve `pfnShouldCollide` condition on `SV_ClipToLinks` by @dystopm in #985
- Minor refactor (add `BoundsIntersect` function) by @Hamdi #986
- Reworked AlertMessage by @s1lentq in https://github.com/rehlds/ReHLDS/commit/93f5775ac26240782981f47ee8e052fb53d30877
- CI/CD update:
- Draw_ValidateCustomLogo: Minor refactoring & cleanup by @s1lentq in https://github.com/rehlds/ReHLDS/commit/174414db81116b3647e7bb1b906417d6a38ed3a3;
- HPAK_ResourceForHash: Remove message with missing custom.hpk by @s1lentq in https://github.com/rehlds/ReHLDS/commit/516bb936271b1cf8523d6f97a421370128a7c964;
- SV_CreateCustomizationList: spew logs in only dev mode by @s1lentq in https://github.com/rehlds/ReHLDS/commit/462fe55fb832209270118b6def6034f8eec6efbf;
- CalcSurfaceExtents: more info in extents error message by @s1lentq in https://github.com/rehlds/ReHLDS/commit/6e6368da300f7d024076e6272faa135280cf3bda;
- Move SV_CheckMovingGround into SV_Physics by @dystopm in #1045;
- `IP` and `IPX` allocation warnings move under `-dev` arg by @SergeyShorokhov in #1071;

## New Contributors
* @dystopm made their first contribution in https://github.com/rehlds/ReHLDS/pull/985
* @anzz1 made their first contribution in https://github.com/rehlds/ReHLDS/pull/1021
* @jonathan-up made their first contribution in https://github.com/rehlds/ReHLDS/pull/1040
* @overl4y made their first contribution in https://github.com/rehlds/ReHLDS/pull/1042
* @stamepicmorg made their first contribution in https://github.com/rehlds/ReHLDS/pull/1058

**Full Changelog**: [3.13.0.788...3.14.0.857](https://github.com/rehlds/rehlds/compare/3.13.0.788...3.14.0.857)

## [`3.13.0.788`](https://github.com/ReHLDS/ReHLDS/releases/tag/3.13.0.788) - 2023-07-12

### Added
- Added `SV_AllowPhysent` hook by @justgo97 in [(#951)](https://github.com/dreamstalker/ReHLDS/pull/951)
- `GetBonePosition`: Added bone index bounds check
- `GetAttachment`: Added attachment index bounds check
- Added more checks for possible `numleaf` overflow

### Fixed
- `SV_BuildSoundMsg`: fix '`\n`' in args check

### Changed
- Revert "change destinition folder for linux build" by @wopox1337 in [(#977)](https://github.com/dreamstalker/ReHLDS/pull/977)
- Allowed the clients to connect on the server of different game: Client should be use `setinfo _gd <game>`
- Increased limit leafs `MAX_MAP_LEAFS` up to `32767`

## New Contributors
- @justgo97 made their first contribution in [(#951)](https://github.com/dreamstalker/ReHLDS/pull/951)

**Full Changelog**: [3.12.0.780...3.13.0.788](https://github.com/ReHLDS/ReHLDS/compare/3.12.0.780...3.13.0.788)

## [`3.12.0.780`](https://github.com/ReHLDS/ReHLDS/releases/tag/3.12.0.780) - 2022-09-19

### Fixed
- `Netchan_CreateFileFragments`: Fixed a very old and rare bug with dlfile while downloading direct from server, when content of resource size is less than header size first fragment.

### Changed
- `API`: Implement `*_Precache_*`, `ClientPrintf`, `CheckUserInfo` and `AddResource` hooks by @ShadowsAdi in [(#903)](https://github.com/dreamstalker/ReHLDS/pull/903)

## New Contributors
* @ShadowsAdi made their first contribution in [(#903)](https://github.com/dreamstalker/ReHLDS/pull/903)

**Full Changelog**: [3.11.0.779...3.12.0.780](https://github.com/ReHLDS/ReHLDS/compare/3.11.0.779...3.12.0.780)

## [`3.11.0.779`](https://github.com/ReHLDS/ReHLDS/releases/tag/3.11.0.779) - 2022-08-24

### Fixed
- `StripUnprintableWorker` did not count the null terminator [e9045e3](https://github.com/dreamstalker/ReHLDS/commit/e9045e3)
- Very old and rare bug in function `Netchan_CreateFileFragments` with dlfile hang while downloading direct from server, when content of resource size is less than header size first fragment [d76b06d](https://github.com/dreamstalker/ReHLDS/commit/d76b06d)

**Full Changelog**: [3.11.0.777...3.11.0.779](https://github.com/ReHLDS/ReHLDS/compare/3.11.0.777...3.11.0.779)

## [`3.11.0.777`](https://github.com/ReHLDS/ReHLDS/releases/tag/3.11.0.777) - 2022-06-20

### Fixed
* Fixed `null or empty` input string in `COM_LoadFile` (`FS_Open` with input empty string `""` will succeed on some POSIX systems)
 - Resolved  [(#919)](https://github.com/dreamstalker/ReHLDS/issues/919)

**Full Changelog**: [3.11.0.776...3.11.0.777](https://github.com/ReHLDS/ReHLDS/compare/3.11.0.776...3.11.0.777)

## [`3.11.0.776`](https://github.com/ReHLDS/ReHLDS/releases/tag/3.11.0.776) - 2022-04-20

### Fixed
* Fixed typo `ZONE_DYNAMIC_SIZE`

**Full Changelog**: [3.11.0.767...3.11.0.776](https://github.com/ReHLDS/ReHLDS/compare/3.11.0.767...3.11.0.776)

## [`3.11.0.767`](https://github.com/ReHLDS/ReHLDS/releases/tag/3.11.0.767) - 2021-10-25

### Added
* Implement `SV_EmitPings()` hook by @francoromaniello in [(#858)](https://github.com/ReHLDS/ReHLDS/pull/858)
* Implement `Con_Printf()` hook by @francoromaniello in [(#861)](https://github.com/ReHLDS/ReHLDS/pull/861)

### Changed
* `API`: Add hooks `ED_Alloc()` & `ED_Free()`. by @StevenKal in [(#867)](https://github.com/ReHLDS/ReHLDS/pull/867)
* `SV_HullForEntity`: better log in `Sys_Error` by @wopox1337 in [(#843)](https://github.com/ReHLDS/ReHLDS/pull/843)
* Update on grammar/spelling by @mlgpero in [(#865)](https://github.com/ReHLDS/ReHLDS/pull/865)

## New Contributors
* @StevenKal made their first contribution in [(#867)](https://github.com/ReHLDS/ReHLDS/pull/867)
* @francoromaniello made their first contribution in [(#858)](https://github.com/ReHLDS/ReHLDS/pull/858)
* @Urufusan made their first contribution in [(#865)](https://github.com/ReHLDS/ReHLDS/pull/865)

**Full Changelog**: [v3.10.0.761...3.11.0.767](https://github.com/ReHLDS/ReHLDS/compare/v3.10.0.761...3.11.0.767)

## [`3.10.0.760`](https://github.com/ReHLDS/ReHLDS/releases/tag/3.10.0.760) - 2021-06-23

### Changed
- Changed the destination folder for `Linux build` [(#842)](https://github.com/ReHLDS/ReHLDS/pull/842).
- Temporary removed `Windows build`. :warning:

**Full Changelog**: [3.10.0.759...3.10.0.760](https://github.com/ReHLDS/ReHLDS/compare/3.10.0.759...3.10.0.760)


## [`3.10.0.761`](https://github.com/ReHLDS/ReHLDS/releases/tag/v3.10.0.761) - 2021-06-23

### Changed
- Reset `m_bSentNewResponse` to allow new connection when the client goes through the full stage of connection (`cl:connect` -> `sv:S2C_CONNECTION` -> `cl:new` -> `SV_New_f`) 
  - Related [3a9bfb9](https://github.com/ReHLDS/ReHLDS/commit/3a9bfb9)

**Full Changelog**: [3.10.0.760...v3.10.0.761](https://github.com/ReHLDS/ReHLDS/compare/3.10.0.760...v3.10.0.761)

## [`3.10.0.760`](https://github.com/ReHLDS/ReHLDS/releases/tag/3.10.0.760) - 2021-06-23

### Changed
- Changed the destination folder for `Linux build` [(#842)](https://github.com/ReHLDS/ReHLDS/pull/842).
- Temporary removed `Windows build`. :warning:

**Full Changelog**: [3.10.0.759...3.10.0.760](https://github.com/ReHLDS/ReHLDS/compare/3.10.0.759...3.10.0.760)

## [`3.10.0.759`](https://github.com/ReHLDS/ReHLDS/releases/tag/3.10.0.759) - 2021-06-22

### Fixed
- Fixed volume checking in emit sound [(#341)](https://github.com/ReHLDS/ReHLDS/pull/341)
- `static_map.h`: fix lowercase convert [(#806)](https://github.com/ReHLDS/ReHLDS/pull/806)
- `SV_New_f`: Deny new connection twice at a time if user messages are received;
  - `SV_ReadClientMessage`: Fixed empty names on bad read.

### Changed
- `sv_user.cpp`: Small code refactoring [(#810)](https://github.com/ReHLDS/ReHLDS/pull/810)
- `ReHLDS API`: Enhanced IGameClient/IRehldsServerData/IRehldsServerStatic interfaces
- `sv_main.cpp`: SV_New_f() uses Q_snprintf() unsafe format. #807 [()](https://github.com/ReHLDS/ReHLDS/pull/807)

**Full Changelog**: [3.9.0.752...3.10.0.759](https://github.com/ReHLDS/ReHLDS/compare/3.9.0.752...3.10.0.759)

## [`3.9.0.752`](https://github.com/ReHLDS/ReHLDS/releases/tag/3.9.0.752) - 2021-06-14

### Added
- `ReHLDS API`: Add GetEntityInit hook [(#832)](https://github.com/ReHLDS/ReHLDS/pull/832)
- Implement CVar `sv_usercmd_custom_random_seed` [(#837)](https://github.com/ReHLDS/ReHLDS/pull/837)

### Fixed
- `HLTV`: Fix crash in ProcessStringCmd [(#838)](https://github.com/ReHLDS/ReHLDS/pull/838)

### Changed
- `SV_ParseMove`, `SV_ParseConsistencyResponse`: check length

**Full Changelog**: [3.8.0.739...3.9.0.752](https://github.com/ReHLDS/ReHLDS/compare/3.8.0.739...3.9.0.752)

## [`3.8.0.739`](https://github.com/ReHLDS/ReHLDS/releases/tag/3.8.0.739) - 2021-04-21

### Added
* Added libraries libm/librt built on `GLIBC` `2.11.1`  [(#827)](https://github.com/ReHLDS/ReHLDS/pull/827)

### Fixed
* `QuaternionSlerp`: Fixed wrong values  [(#763)](https://github.com/ReHLDS/ReHLDS/pull/763)

### Changed
* Updated `Intel C++ Compiler` version `17.0` up to `19.0`

**Full Changelog**: [3.8.0.723...3.8.0.739](https://github.com/ReHLDS/ReHLDS/compare/3.8.0.723...3.8.0.739)

## [`3.8.0.723`](https://github.com/ReHLDS/ReHLDS/releases/tag/3.8.0.723) - 2021-03-23

### Fixed
* `CalcSurfaceExtents:` Fixed a fatal error on some maps due loss of floating point
* `HLTV:` ExecuteString Fix parser  [(#821)](https://github.com/ReHLDS/ReHLDS/pull/821)

### Changed
* `HLTV:` Downgrade GLIBC version

**Full Changelog**: [3.8.0.715...3.8.0.723](https://github.com/ReHLDS/ReHLDS/compare/3.8.0.715...3.8.0.723)

## [`3.8.0.715`](https://github.com/ReHLDS/ReHLDS/releases/tag/3.8.0.715) - 2021-03-18

### Fixed
* Make sure the `timer` is high precision  [(#799)](https://github.com/ReHLDS/ReHLDS/pull/799)

**Full Changelog**: [3.8.0.711...3.8.0.715](https://github.com/ReHLDS/ReHLDS/compare/3.8.0.711...3.8.0.715)

## [`3.8.0.711`](https://github.com/ReHLDS/ReHLDS/releases/tag/3.8.0.711) - 2021-02-06

### Added
* `HLTV`: Added new chatdelay command  [(#777)](https://github.com/ReHLDS/ReHLDS/pull/777)
* `HLTV`: prevent clients from setting userinfo * keys with setinfo command  [(#792)](https://github.com/ReHLDS/ReHLDS/pull/792)
* `Cbuf_Execute`: Add checks commented out for multi-lines  [(#719)](https://github.com/ReHLDS/ReHLDS/pull/719)

### Fixed
* Fixed local-buffer overrun, may undefined behavior with hitboxes blending or crash (reverse-engineering mistake) [722e19d](https://github.com/ReHLDS/ReHLDS/commit/722e19d)
* Fixed dos attack on connection challenges system  [(#802)](https://github.com/ReHLDS/ReHLDS/pull/802)
* Fixed crash `COM_ListMaps`  [(#791)](https://github.com/ReHLDS/ReHLDS/pull/791)

**Full Changelog**: [3.8.0.702...3.8.0.711](https://github.com/ReHLDS/ReHLDS/compare/3.8.0.702...3.8.0.711)

## [`3.8.0.702`](https://github.com/ReHLDS/ReHLDS/releases/tag/3.8.0.702) - 2020-11-09

### Fixed
* Fixed crash `MSG_ReadFloat`

### Changed
* **ReHLDS API:** Implemented `SV_ShouldSendConsistencyList`
* **ReHLDS API:** Bump minor

**Full Changelog**: [3.7.0.698...3.8.0.702](https://github.com/ReHLDS/ReHLDS/compare/3.7.0.698...3.8.0.702)

## [`3.7.0.698`](https://github.com/ReHLDS/ReHLDS/releases/tag/3.7.0.698) - 2020-08-19

### Added
* Graceful shutdown on sigterm  [(#776)](https://github.com/ReHLDS/ReHLDS/pull/776)
  - Add players kick on `SIGINT \ SIGTERM`
  - Add SIGINT & SIGTERM handling linux console

### Changed
* Changed shutdown method

**Full Changelog**: [3.7.0.697...3.7.0.698](https://github.com/ReHLDS/ReHLDS/compare/3.7.0.697...3.7.0.698)

## [`3.7.0.697`](https://github.com/ReHLDS/ReHLDS/releases/tag/3.7.0.697) - 2020-08-10

### Fixed
* **SV_ProcessFile:** Wrap `Con_Printf` in `Con_NetPrintf` to avoid spam in HLDS console

**Full Changelog**: [3.7.0.696...3.7.0.697](https://github.com/ReHLDS/ReHLDS/compare/3.7.0.696...3.7.0.697)

## [`3.7.0.696`](https://github.com/ReHLDS/ReHLDS/releases/tag/3.7.0.696) - 2020-05-18

### Added
* Implement `svc_exec` support in the engine and HLTV [(#737)](https://github.com/ReHLDS/ReHLDS/pull/737)
  - Added `svc_exec` to the list of svc commands in engine
  - Added `svc_exec` support to HLTV code
  - Made the engine code forward-compatible with future svc_* additions
  - Added reserved svc_* slots in the enumerations

**Full Changelog**: [3.7.0.695...3.7.0.696](https://github.com/ReHLDS/ReHLDS/compare/3.7.0.695...3.7.0.696)

## [`3.7.0.695`](https://github.com/ReHLDS/ReHLDS/releases/tag/3.7.0.695) - 2020-04-06

### Fixed
* Vulnerability fix WAD part 2
  - Client-side: Fixed a potential vulnerability from bogus `tempdecal.wad`

**Full Changelog**: [3.7.0.694...3.7.0.695](https://github.com/ReHLDS/ReHLDS/compare/3.7.0.694...3.7.0.695)

## [`3.7.0.694`](https://github.com/ReHLDS/ReHLDS/releases/tag/3.7.0.694) - 2020-03-20

### Fixed
* Vulnerability fix WAD part 1
  - Server-side: Fixed a potential vulnerability from bogus `tempdecal.wad`

**Full Changelog**: [3.7.0.694](https://github.com/ReHLDS/ReHLDS/commits/3.7.0.694)
