@echo off
rem Host-side tests. No board, no PlatformIO: these build with the system g++
rem and run in a second, which is the point - a wire-format or TLS-parser
rem regression should not need two boards to show up.
rem
rem   tests\host\run_tests.bat            build and run everything
rem   tests\host\run_tests.bat parse      only the TlsHello parser test
rem   tests\host\run_tests.bat codec      only the frame codec test
rem   tests\host\run_tests.bat stream     only the byte-stream test
rem   tests\host\run_tests.bat kb         only the knowledge-base core test
rem   tests\host\run_tests.bat sync       only the sync decision/queue test
rem   tests\host\run_tests.bat wf         only the workflow scheduler test
rem   tests\host\run_tests.bat ap         only the app management test
rem   tests\host\run_tests.bat bk         only the backup export/import test
rem   tests\host\run_tests.bat link       only the C5 link state machine test
rem   tests\host\run_tests.bat data       only the data fragment/reassembly test
rem   tests\host\run_tests.bat storage    only the storage policy test
rem   tests\host\run_tests.bat sched      only the run admission scheduler test
rem   tests\host\run_tests.bat events     only the event bus test
rem   tests\host\run_tests.bat stats      only the HTTP timing window test
rem   tests\host\run_tests.bat mon        only the system monitor ring test
rem   tests\host\run_tests.bat auth       only the users/roles/quota test
rem   tests\host\run_tests.bat prov       only the provider policy test
rem   tests\host\run_tests.bat harn      only the agent policy / checkpoint test
rem   tests\host\run_tests.bat skill      only the agent policy / checkpoint test
rem   tests\host\run_tests.bat ui         only the UI document validator test
rem   tests\host\run_tests.bat ws         only the workspace / patch test
rem   tests\host\run_tests.bat sess       only the conversation index test
rem   tests\host\run_tests.bat cl         only the cloud list/reply parser test
rem   tests\host\run_tests.bat usg        only the token usage parser test
rem   tests\host\run_tests.bat http       only the keep-alive decision test
rem   tests\host\run_tests.bat grd        only the buffer-guard sweep test
rem   tests\host\run_tests.bat fz         only the parser fuzz test
rem   tests\host\run_tests.bat md         only the boot-button / run mode test
rem
rem The build products land in tests\host\ and are gitignored.
rem
rem Written as one flat flow on purpose: `call :label` inside a .bat run under
rem PowerShell's cmd /c re-resolves %0 against PATH and fails with "'tests' is not
rem recognized", so there are no subroutines here.
rem
rem Every name below is chosen so it does not resolve to a real directory:
rem cmd's default `NoDefaultCurrentDirectoryInExePath` handling happily runs
rem `tests/host/proto_codec_test.exe`, which makes a missing line look like
rem "nothing to do" instead of a failure.
setlocal enabledelayedexpansion
cd /d "%~dp0..\.."

set FAILED=0
set RAN=0
set ONLY=%1
set DO_CODEC=1
set DO_STREAM=1
set DO_PARSE=1
set DO_LINK=1
set DO_DATA=1
set DO_STORAGE=1
set DO_SCHED=1
set DO_EVENTS=1
set DO_STATS=1
set DO_MON=1
set DO_AUTH=1
set CODE=proto_codec_test
set STRM=proto_stream_test
set PARS=test_parse
set LNKD=c5link_core_test
set DATD=proto_data_test
set STGD=storage_core_test
set SCHD=sched_core_test
set EVBD=eventbus_core_test
set STSD=http_stats_core_test
set MOND=monitor_core_test
set AUTD=auth_core_test
set DO_PROV=1
set PROVD=provider_core_test
set DO_HARN=1
set DO_SKILL=1
set DO_UI=1
set UID=ui_core_test
set DO_WS=1
set WSD=workspace_core_test
set DO_AD=1
set ADD=appdata_core_test
set DO_KB=1
set KBD=kb_core_test
set DO_SY=1
set SYD=sync_core_test
set DO_WF=1
set WFD=workflow_core_test
set DO_AP=1
set APD=appmgr_core_test
set DO_BK=1
set BKD=backup_core_test
set DO_CL=1
set CLD=cloudlink_core_test
set DO_URL=1
set URLD=url_core_test
set DO_USG=1
set USGD=usage_core_test
set DO_HTTP=1
set HTTPD=http_core_test
set DO_GRD=1
set GRDD=guard_sweep_test
set DO_FZ=1
set FZD=parse_fuzz_test
set DO_MD=1
set MDD=mode_core_test
set DO_SESS=1
set HARN=harness_core_test
set SESD=session_core_test
set SRC=%~dp0

if /i "%ONLY%"=="ap" set DO_URL=0& set DO_CODEC=0& set DO_STREAM=0& set DO_PARSE=0& set DO_LINK=0& set DO_DATA=0& set DO_STORAGE=0& set DO_SCHED=0& set DO_EVENTS=0& set DO_STATS=0& set DO_MON=0& set DO_AUTH=0& set DO_PROV=0& set DO_SESS=0& set DO_HARN=0& set DO_SKILL=0& set DO_UI=0& set DO_WS=0& set DO_AD=0& set DO_KB=0& set DO_SY=0& set DO_WF=0& set DO_BK=0& set DO_CL=0& set DO_USG=0& set DO_HTTP=0& set DO_GRD=0& set DO_FZ=0& set DO_MD=0
if /i "%ONLY%"=="bk" set DO_URL=0& set DO_CODEC=0&& set DO_STREAM=0&& set DO_PARSE=0&& set DO_LINK=0&& set DO_DATA=0&& set DO_STORAGE=0&& set DO_SCHED=0&& set DO_EVENTS=0&& set DO_STATS=0&& set DO_MON=0&& set DO_AUTH=0&& set DO_PROV=0&& set DO_SESS=0&& set DO_HARN=0&& set DO_SKILL=0&& set DO_UI=0&& set DO_WS=0&& set DO_AD=0&& set DO_KB=0&& set DO_SY=0&& set DO_WF=0&& set DO_BK=0& set DO_AP=0& set DO_BK=1& set DO_CL=0& set DO_USG=0& set DO_HTTP=0& set DO_GRD=0& set DO_FZ=0& set DO_MD=0
if /i "%ONLY%"=="wf" set DO_URL=0& set DO_CODEC=0& set DO_STREAM=0& set DO_PARSE=0& set DO_LINK=0& set DO_DATA=0& set DO_STORAGE=0& set DO_SCHED=0& set DO_EVENTS=0& set DO_STATS=0& set DO_MON=0& set DO_AUTH=0& set DO_PROV=0& set DO_SESS=0& set DO_HARN=0& set DO_SKILL=0& set DO_UI=0& set DO_WS=0& set DO_AD=0& set DO_KB=0& set DO_SY=0& set DO_AP=0& set DO_BK=0& set DO_CL=0& set DO_USG=0& set DO_HTTP=0& set DO_GRD=0& set DO_FZ=0& set DO_MD=0
if /i "%ONLY%"=="codec" set DO_URL=0& set DO_STREAM=0& set DO_PARSE=0& set DO_LINK=0& set DO_DATA=0& set DO_STORAGE=0& set DO_SCHED=0& set DO_EVENTS=0& set DO_STATS=0& set DO_MON=0& set DO_AUTH=0& set DO_PROV=0& set DO_SESS=0& set DO_HARN=0& set DO_SKILL=0& set DO_UI=0& set DO_WS=0& set DO_AD=0& set DO_KB=0& set DO_SY=0& set DO_WF=0& set DO_AP=0& set DO_BK=0& set DO_CL=0& set DO_USG=0& set DO_HTTP=0& set DO_GRD=0& set DO_FZ=0& set DO_MD=0
if /i "%ONLY%"=="stream" set DO_URL=0& set DO_CODEC=0& set DO_PARSE=0& set DO_LINK=0& set DO_DATA=0& set DO_STORAGE=0& set DO_SCHED=0& set DO_EVENTS=0& set DO_STATS=0& set DO_MON=0& set DO_AUTH=0& set DO_PROV=0& set DO_SESS=0& set DO_HARN=0& set DO_SKILL=0& set DO_UI=0& set DO_WS=0& set DO_AD=0& set DO_KB=0& set DO_SY=0& set DO_WF=0& set DO_AP=0& set DO_BK=0& set DO_CL=0& set DO_USG=0& set DO_HTTP=0& set DO_GRD=0& set DO_FZ=0& set DO_MD=0
if /i "%ONLY%"=="parse" set DO_URL=0& set DO_CODEC=0& set DO_STREAM=0& set DO_LINK=0& set DO_DATA=0& set DO_STORAGE=0& set DO_SCHED=0& set DO_EVENTS=0& set DO_STATS=0& set DO_MON=0& set DO_AUTH=0& set DO_PROV=0& set DO_SESS=0& set DO_HARN=0& set DO_SKILL=0& set DO_UI=0& set DO_WS=0& set DO_AD=0& set DO_KB=0& set DO_SY=0& set DO_WF=0& set DO_AP=0& set DO_BK=0& set DO_CL=0& set DO_USG=0& set DO_HTTP=0& set DO_GRD=0& set DO_FZ=0& set DO_MD=0
if /i "%ONLY%"=="link" set DO_URL=0& set DO_CODEC=0& set DO_STREAM=0& set DO_PARSE=0& set DO_DATA=0& set DO_STORAGE=0& set DO_SCHED=0& set DO_EVENTS=0& set DO_STATS=0& set DO_MON=0& set DO_AUTH=0& set DO_PROV=0& set DO_SESS=0& set DO_HARN=0& set DO_SKILL=0& set DO_UI=0& set DO_WS=0& set DO_AD=0& set DO_KB=0& set DO_SY=0& set DO_WF=0& set DO_AP=0& set DO_BK=0& set DO_CL=0& set DO_USG=0& set DO_HTTP=0& set DO_GRD=0& set DO_FZ=0& set DO_MD=0
if /i "%ONLY%"=="data" set DO_URL=0& set DO_CODEC=0& set DO_STREAM=0& set DO_PARSE=0& set DO_LINK=0& set DO_STORAGE=0& set DO_SCHED=0& set DO_EVENTS=0& set DO_STATS=0& set DO_MON=0& set DO_AUTH=0& set DO_PROV=0& set DO_SESS=0& set DO_HARN=0& set DO_SKILL=0& set DO_UI=0& set DO_WS=0& set DO_AD=0& set DO_KB=0& set DO_SY=0& set DO_WF=0& set DO_AP=0& set DO_BK=0& set DO_CL=0& set DO_USG=0& set DO_HTTP=0& set DO_GRD=0& set DO_FZ=0& set DO_MD=0
if /i "%ONLY%"=="storage" set DO_URL=0& set DO_CODEC=0& set DO_STREAM=0& set DO_PARSE=0& set DO_LINK=0& set DO_DATA=0& set DO_SCHED=0& set DO_EVENTS=0& set DO_STATS=0& set DO_MON=0& set DO_AUTH=0& set DO_PROV=0& set DO_SESS=0& set DO_HARN=0& set DO_SKILL=0& set DO_UI=0& set DO_WS=0& set DO_AD=0& set DO_KB=0& set DO_SY=0& set DO_WF=0& set DO_AP=0& set DO_BK=0& set DO_CL=0& set DO_USG=0& set DO_HTTP=0& set DO_GRD=0& set DO_FZ=0& set DO_MD=0
if /i "%ONLY%"=="sched" set DO_URL=0& set DO_CODEC=0& set DO_STREAM=0& set DO_PARSE=0& set DO_LINK=0& set DO_DATA=0& set DO_STORAGE=0& set DO_EVENTS=0& set DO_STATS=0& set DO_MON=0& set DO_AUTH=0& set DO_PROV=0& set DO_SESS=0& set DO_HARN=0& set DO_SKILL=0& set DO_UI=0& set DO_WS=0& set DO_AD=0& set DO_KB=0& set DO_SY=0& set DO_WF=0& set DO_AP=0& set DO_BK=0& set DO_CL=0& set DO_USG=0& set DO_HTTP=0& set DO_GRD=0& set DO_FZ=0& set DO_MD=0
if /i "%ONLY%"=="events" set DO_URL=0& set DO_CODEC=0& set DO_STREAM=0& set DO_PARSE=0& set DO_LINK=0& set DO_DATA=0& set DO_STORAGE=0& set DO_SCHED=0& set DO_STATS=0& set DO_MON=0& set DO_AUTH=0& set DO_PROV=0& set DO_SESS=0& set DO_HARN=0& set DO_SKILL=0& set DO_UI=0& set DO_WS=0& set DO_AD=0& set DO_KB=0& set DO_SY=0& set DO_WF=0& set DO_AP=0& set DO_BK=0& set DO_CL=0& set DO_USG=0& set DO_HTTP=0& set DO_GRD=0& set DO_FZ=0& set DO_MD=0
if /i "%ONLY%"=="mon" set DO_URL=0& set DO_CODEC=0& set DO_STREAM=0& set DO_PARSE=0& set DO_LINK=0& set DO_DATA=0& set DO_STORAGE=0& set DO_SCHED=0& set DO_EVENTS=0& set DO_STATS=0& set DO_AUTH=0& set DO_PROV=0& set DO_SESS=0& set DO_HARN=0& set DO_SKILL=0& set DO_UI=0& set DO_WS=0& set DO_AD=0& set DO_KB=0& set DO_SY=0& set DO_WF=0& set DO_AP=0& set DO_BK=0& set DO_CL=0& set DO_USG=0& set DO_HTTP=0& set DO_GRD=0& set DO_FZ=0& set DO_MD=0
if /i "%ONLY%"=="stats" set DO_URL=0& set DO_CODEC=0& set DO_STREAM=0& set DO_PARSE=0& set DO_LINK=0& set DO_DATA=0& set DO_STORAGE=0& set DO_SCHED=0& set DO_EVENTS=0& set DO_AUTH=0& set DO_PROV=0& set DO_SESS=0& set DO_HARN=0& set DO_SKILL=0& set DO_UI=0& set DO_WS=0& set DO_AD=0& set DO_KB=0& set DO_SY=0& set DO_WF=0& set DO_AP=0& set DO_BK=0& set DO_CL=0& set DO_USG=0& set DO_HTTP=0& set DO_GRD=0& set DO_FZ=0& set DO_MD=0
if /i "%ONLY%"=="auth" set DO_URL=0& set DO_CODEC=0& set DO_STREAM=0& set DO_PARSE=0& set DO_LINK=0& set DO_DATA=0& set DO_STORAGE=0& set DO_SCHED=0& set DO_EVENTS=0& set DO_STATS=0& set DO_MON=0& set DO_PROV=0& set DO_SESS=0& set DO_HARN=0& set DO_SKILL=0& set DO_UI=0& set DO_WS=0& set DO_AD=0& set DO_KB=0& set DO_SY=0& set DO_WF=0& set DO_AP=0& set DO_BK=0& set DO_CL=0& set DO_USG=0& set DO_HTTP=0& set DO_GRD=0& set DO_FZ=0& set DO_MD=0
if /i "%ONLY%"=="prov" set DO_URL=0& set DO_CODEC=0& set DO_STREAM=0& set DO_PARSE=0& set DO_LINK=0& set DO_DATA=0& set DO_STORAGE=0& set DO_SCHED=0& set DO_EVENTS=0& set DO_STATS=0& set DO_MON=0& set DO_AUTH=0& set DO_SESS=0& set DO_HARN=0& set DO_SKILL=0& set DO_UI=0& set DO_WS=0& set DO_AD=0& set DO_KB=0& set DO_SY=0& set DO_WF=0& set DO_AP=0& set DO_BK=0& set DO_CL=0& set DO_USG=0& set DO_HTTP=0& set DO_GRD=0& set DO_FZ=0& set DO_MD=0
if /i "%ONLY%"=="harn" set DO_URL=0& set DO_CODEC=0& set DO_STREAM=0& set DO_LINK=0& set DO_DATA=0& set DO_STORAGE=0& set DO_SCHED=0& set DO_EVENTS=0& set DO_STATS=0& set DO_MON=0& set DO_AUTH=0& set DO_PROV=0& set DO_SESS=0& set DO_PARSE=0& set DO_HARN=1& set DO_SKILL=0& set DO_UI=0& set DO_WS=0& set DO_AD=0& set DO_KB=0& set DO_SY=0& set DO_WF=0& set DO_AP=0& set DO_BK=0& set DO_CL=0& set DO_USG=0& set DO_HTTP=0& set DO_GRD=0& set DO_FZ=0& set DO_MD=0
if /i "%ONLY%"=="skill" set DO_URL=0& set DO_CODEC=0& set DO_STREAM=0& set DO_PARSE=0& set DO_LINK=0& set DO_DATA=0& set DO_STORAGE=0& set DO_SCHED=0& set DO_EVENTS=0& set DO_STATS=0& set DO_MON=0& set DO_AUTH=0& set DO_PROV=0& set DO_HARN=0& set DO_SESS=0& set DO_SKILL=1& set DO_UI=0& set DO_WS=0& set DO_AD=0& set DO_KB=0& set DO_SY=0& set DO_WF=0& set DO_AP=0& set DO_BK=0& set DO_CL=0& set DO_USG=0& set DO_HTTP=0& set DO_GRD=0& set DO_FZ=0& set DO_MD=0
if /i "%ONLY%"=="ui" set DO_URL=0& set DO_CODEC=0& set DO_STREAM=0& set DO_PARSE=0& set DO_LINK=0& set DO_DATA=0& set DO_STORAGE=0& set DO_SCHED=0& set DO_EVENTS=0& set DO_STATS=0& set DO_MON=0& set DO_AUTH=0& set DO_PROV=0& set DO_HARN=0& set DO_SESS=0& set DO_SKILL=0& set DO_UI=1& set DO_WS=0& set DO_AD=0& set DO_KB=0& set DO_SY=0& set DO_WF=0& set DO_AP=0& set DO_BK=0& set DO_CL=0& set DO_USG=0& set DO_HTTP=0& set DO_GRD=0& set DO_FZ=0& set DO_MD=0
if /i "%ONLY%"=="ws" set DO_URL=0& set DO_CODEC=0& set DO_STREAM=0& set DO_PARSE=0& set DO_LINK=0& set DO_DATA=0& set DO_STORAGE=0& set DO_SCHED=0& set DO_EVENTS=0& set DO_STATS=0& set DO_MON=0& set DO_AUTH=0& set DO_PROV=0& set DO_SESS=0& set DO_HARN=0& set DO_SKILL=0& set DO_UI=0& set DO_WS=1& set DO_AD=0& set DO_KB=0& set DO_SY=0& set DO_WF=0& set DO_AP=0& set DO_BK=0& set DO_CL=0& set DO_USG=0& set DO_HTTP=0& set DO_GRD=0& set DO_FZ=0& set DO_MD=0
if /i "%ONLY%"=="ad" set DO_URL=0& set DO_CODEC=0& set DO_STREAM=0& set DO_PARSE=0& set DO_LINK=0& set DO_DATA=0& set DO_STORAGE=0& set DO_SCHED=0& set DO_EVENTS=0& set DO_STATS=0& set DO_MON=0& set DO_AUTH=0& set DO_PROV=0& set DO_SESS=0& set DO_HARN=0& set DO_SKILL=0& set DO_UI=0& set DO_WS=0& set DO_AD=1& set DO_KB=0& set DO_SY=0& set DO_WF=0& set DO_AP=0& set DO_BK=0& set DO_CL=0& set DO_USG=0& set DO_HTTP=0& set DO_GRD=0& set DO_FZ=0& set DO_MD=0
if /i "%ONLY%"=="kb" set DO_URL=0& set DO_CODEC=0& set DO_STREAM=0& set DO_PARSE=0& set DO_LINK=0& set DO_DATA=0& set DO_STORAGE=0& set DO_SCHED=0& set DO_EVENTS=0& set DO_STATS=0& set DO_MON=0& set DO_AUTH=0& set DO_PROV=0& set DO_SESS=0& set DO_HARN=0& set DO_SKILL=0& set DO_UI=0& set DO_WS=0& set DO_AD=0& set DO_KB=1& set DO_SY=0& set DO_WF=0& set DO_AP=0& set DO_BK=0& set DO_CL=0& set DO_USG=0& set DO_HTTP=0& set DO_GRD=0& set DO_FZ=0& set DO_MD=0
if /i "%ONLY%"=="sess" set DO_URL=0& set DO_CODEC=0& set DO_STREAM=0& set DO_PARSE=0& set DO_LINK=0& set DO_DATA=0& set DO_STORAGE=0& set DO_SCHED=0& set DO_EVENTS=0& set DO_STATS=0& set DO_MON=0& set DO_AUTH=0& set DO_PROV=0& set DO_HARN=0& set DO_SKILL=0& set DO_UI=0& set DO_WS=0& set DO_AD=0& set DO_KB=0& set DO_SY=0& set DO_SESS=1& set DO_WF=0& set DO_AP=0& set DO_BK=0& set DO_CL=0& set DO_USG=0& set DO_HTTP=0& set DO_GRD=0& set DO_FZ=0& set DO_MD=0
if /i "%ONLY%"=="sync" set DO_URL=0& set DO_CODEC=0& set DO_STREAM=0& set DO_PARSE=0& set DO_LINK=0& set DO_DATA=0& set DO_STORAGE=0& set DO_SCHED=0& set DO_EVENTS=0& set DO_STATS=0& set DO_MON=0& set DO_AUTH=0& set DO_PROV=0& set DO_HARN=0& set DO_SKILL=0& set DO_UI=0& set DO_WS=0& set DO_AD=0& set DO_KB=0& set DO_SY=1& set DO_SESS=0& set DO_WF=0& set DO_AP=0& set DO_BK=0& set DO_CL=0& set DO_USG=0& set DO_HTTP=0& set DO_GRD=0& set DO_FZ=0& set DO_MD=0
if /i "%ONLY%"=="cl" set DO_URL=0& set DO_CODEC=0& set DO_STREAM=0& set DO_PARSE=0& set DO_LINK=0& set DO_DATA=0& set DO_STORAGE=0& set DO_SCHED=0& set DO_EVENTS=0& set DO_STATS=0& set DO_MON=0& set DO_AUTH=0& set DO_PROV=0& set DO_SESS=0& set DO_HARN=0& set DO_SKILL=0& set DO_UI=0& set DO_WS=0& set DO_AD=0& set DO_KB=0& set DO_SY=0& set DO_WF=0& set DO_AP=0& set DO_BK=0& set DO_CL=1& set DO_USG=0& set DO_HTTP=0& set DO_GRD=0& set DO_FZ=0& set DO_MD=0
if /i "%ONLY%"=="usg" set DO_URL=0& set DO_CODEC=0& set DO_STREAM=0& set DO_PARSE=0& set DO_LINK=0& set DO_DATA=0& set DO_STORAGE=0& set DO_SCHED=0& set DO_EVENTS=0& set DO_STATS=0& set DO_MON=0& set DO_AUTH=0& set DO_PROV=0& set DO_SESS=0& set DO_HARN=0& set DO_SKILL=0& set DO_UI=0& set DO_WS=0& set DO_AD=0& set DO_KB=0& set DO_SY=0& set DO_WF=0& set DO_AP=0& set DO_BK=0& set DO_CL=0& set DO_USG=1& set DO_HTTP=0& set DO_GRD=0& set DO_FZ=0& set DO_MD=0
if /i "%ONLY%"=="http" set DO_URL=0& set DO_CODEC=0& set DO_STREAM=0& set DO_PARSE=0& set DO_LINK=0& set DO_DATA=0& set DO_STORAGE=0& set DO_SCHED=0& set DO_EVENTS=0& set DO_STATS=0& set DO_MON=0& set DO_AUTH=0& set DO_PROV=0& set DO_SESS=0& set DO_HARN=0& set DO_SKILL=0& set DO_UI=0& set DO_WS=0& set DO_AD=0& set DO_KB=0& set DO_SY=0& set DO_WF=0& set DO_AP=0& set DO_BK=0& set DO_CL=0& set DO_USG=0& set DO_HTTP=1& set DO_GRD=0& set DO_FZ=0& set DO_MD=0
if /i "%ONLY%"=="url" set DO_CODEC=0& set DO_STREAM=0& set DO_PARSE=0& set DO_LINK=0& set DO_DATA=0& set DO_STORAGE=0& set DO_SCHED=0& set DO_EVENTS=0& set DO_STATS=0& set DO_MON=0& set DO_AUTH=0& set DO_PROV=0& set DO_SESS=0& set DO_HARN=0& set DO_SKILL=0& set DO_UI=0& set DO_WS=0& set DO_AD=0& set DO_KB=0& set DO_SY=0& set DO_WF=0& set DO_AP=0& set DO_BK=0& set DO_CL=1& set DO_USG=0& set DO_HTTP=0& set DO_GRD=0& set DO_FZ=0& set DO_MD=0
if /i "%ONLY%"=="md" set DO_MD=1& set DO_FZ=0& set DO_GRD=0& set DO_URL=0& set DO_CODEC=0& set DO_STREAM=0& set DO_PARSE=0& set DO_LINK=0& set DO_DATA=0& set DO_STORAGE=0& set DO_SCHED=0& set DO_EVENTS=0& set DO_STATS=0& set DO_MON=0& set DO_AUTH=0& set DO_PROV=0& set DO_SESS=0& set DO_HARN=0& set DO_SKILL=0& set DO_UI=0& set DO_WS=0& set DO_AD=0& set DO_KB=0& set DO_SY=0& set DO_WF=0& set DO_AP=0& set DO_BK=0& set DO_CL=0& set DO_USG=0& set DO_HTTP=0
if /i "%ONLY%"=="fz" set DO_FZ=1& set DO_GRD=0& set DO_URL=0& set DO_CODEC=0& set DO_STREAM=0& set DO_PARSE=0& set DO_LINK=0& set DO_DATA=0& set DO_STORAGE=0& set DO_SCHED=0& set DO_EVENTS=0& set DO_STATS=0& set DO_MON=0& set DO_AUTH=0& set DO_PROV=0& set DO_SESS=0& set DO_HARN=0& set DO_SKILL=0& set DO_UI=0& set DO_WS=0& set DO_AD=0& set DO_KB=0& set DO_SY=0& set DO_WF=0& set DO_AP=0& set DO_BK=0& set DO_CL=0& set DO_USG=0& set DO_HTTP=0
if /i "%ONLY%"=="grd" set DO_GRD=1& set DO_URL=0& set DO_CODEC=0& set DO_STREAM=0& set DO_PARSE=0& set DO_LINK=0& set DO_DATA=0& set DO_STORAGE=0& set DO_SCHED=0& set DO_EVENTS=0& set DO_STATS=0& set DO_MON=0& set DO_AUTH=0& set DO_PROV=0& set DO_SESS=0& set DO_HARN=0& set DO_SKILL=0& set DO_UI=0& set DO_WS=0& set DO_AD=0& set DO_KB=0& set DO_SY=0& set DO_WF=0& set DO_BK=0& set DO_CL=0& set DO_USG=0& set DO_HTTP=0& set DO_AP=0& set DO_FZ=0& set DO_MD=0

if %DO_CODEC%==1 goto codec
goto after_codec

:codec
set /a RAN+=1
echo [codec] building
g++ -std=c++17 -O2 -Wall -Wextra -I protocol -I tests/host ^
    tests/host/proto_codec_test.cpp protocol/proto_codec.c ^
    -o tests/host/proto_codec_test.exe
if errorlevel 1 (set FAILED=1& goto after_codec)
"%SRC%%CODE%.exe"
if errorlevel 1 set FAILED=1

:after_codec
if %DO_STREAM%==1 goto stream
goto after_stream

:stream
set /a RAN+=1
echo [stream] building
g++ -std=c++17 -O2 -Wall -Wextra -I protocol -I tests/host ^
    tests/host/proto_stream_test.cpp protocol/proto_codec.c ^
    -o tests/host/proto_stream_test.exe
if errorlevel 1 (set FAILED=1& goto after_stream)
"%SRC%%STRM%.exe"
if errorlevel 1 set FAILED=1

:after_stream
if %DO_LINK%==1 goto link
goto after_link

:link
set /a RAN+=1
echo [link] building
g++ -std=c++17 -O2 -Wall -Wextra -I protocol -I tests/host ^
    tests/host/c5link_core_test.cpp protocol/c5link_core.c protocol/proto_codec.c ^
    -o tests/host/c5link_core_test.exe
if errorlevel 1 (set FAILED=1& goto after_link)
"%SRC%%LNKD%.exe"
if errorlevel 1 set FAILED=1

:after_link
if %DO_DATA%==1 goto data
goto after_data

:data
set /a RAN+=1
echo [data] building
g++ -std=c++17 -O2 -Wall -Wextra -I protocol -I tests/host ^
    tests/host/proto_data_test.cpp protocol/proto_data.c ^
    -o tests/host/proto_data_test.exe
if errorlevel 1 (set FAILED=1& goto after_data)
"%SRC%%DATD%.exe"
if errorlevel 1 set FAILED=1

:after_data
if %DO_STORAGE%==1 goto storage
goto after_storage

:storage
set /a RAN+=1
echo [storage] building
g++ -std=c++17 -O2 -Wall -Wextra -I protocol -I tests/host ^
    tests/host/storage_core_test.cpp protocol/storage_core.c ^
    -o tests/host/storage_core_test.exe
if errorlevel 1 (set FAILED=1& goto after_storage)
"%SRC%%STGD%.exe"
if errorlevel 1 set FAILED=1

:after_storage
if %DO_SCHED%==1 goto sched
goto after_sched

:sched
set /a RAN+=1
echo [sched] building
g++ -std=c++17 -O2 -Wall -Wextra -I protocol -I tests/host ^
    tests/host/sched_core_test.cpp protocol/sched_core.c ^
    -o tests/host/sched_core_test.exe
if errorlevel 1 (set FAILED=1& goto after_sched)
"%SRC%%SCHD%.exe"
if errorlevel 1 set FAILED=1

:after_sched
if %DO_EVENTS%==1 goto events
goto after_events

:events
set /a RAN+=1
echo [events] building
g++ -std=c++17 -O2 -Wall -Wextra -I protocol -I tests/host ^
    tests/host/eventbus_core_test.cpp protocol/eventbus_core.c ^
    -o tests/host/eventbus_core_test.exe
if errorlevel 1 (set FAILED=1& goto after_events)
"%SRC%%EVBD%.exe"
if errorlevel 1 set FAILED=1

:after_events
if %DO_STATS%==1 goto stats
goto after_stats

:stats
set /a RAN+=1
echo [stats] building
g++ -std=c++17 -O2 -Wall -Wextra -I protocol -I tests/host ^
    tests/host/http_stats_core_test.cpp protocol/http_stats_core.c ^
    -o tests/host/http_stats_core_test.exe
if errorlevel 1 (set FAILED=1& goto after_stats)
"%SRC%%STSD%.exe"
if errorlevel 1 set FAILED=1

:after_stats
:mon
if %DO_MON%==0 goto after_mon
set /a RAN+=1
echo [mon] building
g++ -std=c++17 -O2 -Wall -Wextra -I protocol -I tests/host ^
    tests/host/monitor_core_test.cpp protocol/monitor_core.c ^
    -o tests/host/monitor_core_test.exe
if errorlevel 1 (set FAILED=1& goto after_mon)
"%SRC%monitor_core_test.exe"
if errorlevel 1 set FAILED=1

:after_mon
if %DO_AUTH%==1 goto auth
goto after_auth

:auth
set /a RAN+=1
echo [auth] building
g++ -std=c++17 -O2 -Wall -Wextra -I protocol -I tests/host ^
    tests/host/auth_core_test.cpp protocol/auth_core.c ^
    -o tests/host/auth_core_test.exe
if errorlevel 1 (set FAILED=1& goto after_auth)
"%SRC%%AUTD%.exe"
if errorlevel 1 set FAILED=1

:after_auth
if %DO_PROV%==1 goto prov
goto after_prov

:prov
set /a RAN+=1
echo [prov] building
g++ -std=c++17 -O2 -Wall -Wextra -I protocol -I tests/host ^
    tests/host/provider_core_test.cpp protocol/provider_core.c ^
    -o tests/host/provider_core_test.exe
if errorlevel 1 (set FAILED=1& goto after_prov)
"%SRC%%PROVD%.exe"
if errorlevel 1 set FAILED=1

:after_prov
if %DO_SESS%==1 goto sess
goto after_sess

:sess
set /a RAN+=1
echo [sess] building
g++ -std=c++17 -O2 -Wall -Wextra -I protocol -I tests/host ^
    tests/host/session_core_test.cpp protocol/session_core.c ^
    -o tests/host/session_core_test.exe
if errorlevel 1 (set FAILED=1& goto after_sess)
"%SRC%%SESD%.exe"
if errorlevel 1 set FAILED=1

:after_sess
:harn
if %DO_HARN%==0 goto after_harn
set /a RAN+=1
echo [harn] building
g++ -std=c++17 -O2 -Wall -Wextra -I protocol -I tests/host ^
    tests/host/harness_core_test.cpp protocol/harness_core.c ^
    -o tests/host/harness_core_test.exe
if errorlevel 1 (set FAILED=1& goto after_harn)
"%SRC%harness_core_test.exe"
if errorlevel 1 set FAILED=1

:after_harn

:skill
if %DO_SKILL%==0 goto after_skill
echo.
echo == skills_core ==
g++ -std=c++17 -O2 -Wall -Wextra -I protocol -I tests/host ^
  tests/host/skills_core_test.cpp ^
  protocol/skills_core.c ^
  -o tests/host/skills_core_test.exe
if errorlevel 1 (set FAILED=1& goto after_skill)
set /a RAN+=1
"%SRC%skills_core_test.exe"
if not "%ERRORLEVEL%"=="0" (set FAILED=1& goto after_skill)
:after_skill

:ui
if %DO_UI%==0 goto after_ui
echo.
echo == ui_core ==
g++ -std=c++17 -O2 -Wall -Wextra -I protocol -I tests/host ^
  tests/host/ui_core_test.cpp ^
  protocol/ui_core.c ^
  -o tests/host/ui_core_test.exe
if errorlevel 1 (set FAILED=1& goto after_ui)
set /a RAN+=1
"%SRC%ui_core_test.exe"
if not "%ERRORLEVEL%"=="0" (set FAILED=1& goto after_ui)
:after_ui

:ws
if %DO_WS%==0 goto after_ws
echo.
echo == workspace_core ==
g++ -std=c++17 -O2 -Wall -Wextra -I protocol -I tests/host ^
  tests/host/workspace_core_test.cpp ^
  protocol/workspace_core.c ^
  -o tests/host/workspace_core_test.exe
if errorlevel 1 (set FAILED=1& goto after_ws)
set /a RAN+=1
"%SRC%workspace_core_test.exe"
if not "%ERRORLEVEL%"=="0" (set FAILED=1& goto after_ws)
:after_ws
:ad
if %DO_AD%==0 goto after_ad
echo.
echo == appdata_core ==
g++ -std=c++17 -O2 -Wall -Wextra -I protocol -I tests/host ^
  tests/host/appdata_core_test.cpp ^
  protocol/appdata_core.c ^
  -o tests/host/appdata_core_test.exe
if errorlevel 1 (set FAILED=1& goto after_ad)
set /a RAN+=1
"%SRC%appdata_core_test.exe"
if not "%ERRORLEVEL%"=="0" (set FAILED=1& goto after_ad)
:after_ad
:kb
if %DO_KB%==0 goto after_kb
echo.
echo == kb_core ==
g++ -std=c++17 -O2 -Wall -Wextra -I protocol -I tests/host ^
  tests/host/kb_core_test.cpp ^
  protocol/kb_core.c ^
  -o tests/host/kb_core_test.exe
if errorlevel 1 (set FAILED=1& goto after_kb)
set /a RAN+=1
"%SRC%kb_core_test.exe"
if not "%ERRORLEVEL%"=="0" (set FAILED=1& goto after_kb)
:after_kb

:sy
if %DO_SY%==0 goto after_sy
echo.
echo == sync_core ==
g++ -std=c++17 -O2 -Wall -Wextra -I protocol -I tests/host ^
  tests/host/sync_core_test.cpp ^
  protocol/sync_core.c ^
  -o tests/host/sync_core_test.exe
if errorlevel 1 (set FAILED=1& goto after_sy)
set /a RAN+=1
"%SRC%sync_core_test.exe"
if not "%ERRORLEVEL%"=="0" (set FAILED=1& goto after_sy)
:after_sy
:wf
if %DO_WF%==0 goto after_wf
echo.
echo == workflow_core ==
g++ -std=c++17 -O2 -Wall -Wextra -I protocol -I tests/host ^
  tests/host/workflow_core_test.cpp ^
  protocol/workflow_core.c ^
  -o tests/host/workflow_core_test.exe
if errorlevel 1 (set FAILED=1& goto after_wf)
set /a RAN+=1
"%SRC%workflow_core_test.exe"
if not "%ERRORLEVEL%"=="0" (set FAILED=1& goto after_wf)
:after_wf
:ap
if %DO_AP%==0 goto after_ap
echo.
echo == appmgr_core ==
g++ -std=c++17 -O2 -Wall -Wextra -I protocol -I tests/host ^
  tests/host/appmgr_core_test.cpp ^
  protocol/appmgr_core.c ^
  -o tests/host/appmgr_core_test.exe
if errorlevel 1 (set FAILED=1& goto after_ap)
set /a RAN+=1
"%SRC%appmgr_core_test.exe"
if not "%ERRORLEVEL%"=="0" (set FAILED=1& goto after_ap)
:after_ap

:bk
if %DO_BK%==0 goto after_bk
echo.
echo == backup_core ==
g++ -std=c++17 -O2 -Wall -Wextra -I protocol -I tests/host ^
  tests/host/backup_core_test.cpp ^
  protocol/backup_core.c ^
  -o tests/host/backup_core_test.exe
if errorlevel 1 (set FAILED=1& goto after_bk)
set /a RAN+=1
"%SRC%backup_core_test.exe"
if not "%ERRORLEVEL%"=="0" (set FAILED=1& goto after_bk)
:after_bk

:cl
if %DO_CL%==0 goto after_cl
echo.
echo == cloudlink_core ==
g++ -std=c++17 -O2 -Wall -Wextra -I protocol -I tests/host ^
  tests/host/cloudlink_core_test.cpp ^
  protocol/cloudlink_core.c ^
  protocol/sync_core.c ^
  -o tests/host/cloudlink_core_test.exe
if errorlevel 1 (set FAILED=1& goto after_cl)
set /a RAN+=1
"%SRC%cloudlink_core_test.exe"
if not "%ERRORLEVEL%"=="0" (set FAILED=1& goto after_cl)
:after_cl


:url
if %DO_URL%==0 goto after_url
echo.
echo == url_core ==
g++ -std=c++17 -O2 -Wall -Wextra -I protocol -I tests/host ^
  tests/host/url_core_test.cpp ^
  protocol/url_core.c ^
  -o tests/host/url_core_test.exe
if errorlevel 1 (set FAILED=1& goto after_url)
set /a RAN+=1
"%SRC%url_core_test.exe"
if not "%ERRORLEVEL%"=="0" (set FAILED=1& goto after_url)
:after_url

if %DO_USG%==1 goto usg

:usg
if %DO_USG%==0 goto after_usg
echo.
echo == usage_core ==
g++ -std=c++17 -O2 -Wall -Wextra -I protocol -I tests/host ^
  tests/host/usage_core_test.cpp ^
  protocol/usage_core.c ^
  -o tests/host/usage_core_test.exe
if errorlevel 1 (set FAILED=1& goto after_usg)
set /a RAN+=1
"%SRC%usage_core_test.exe"
if not "%ERRORLEVEL%"=="0" (set FAILED=1& goto after_usg)
:after_usg

if %DO_HTTP%==1 goto http

:http
if %DO_HTTP%==0 goto after_http
echo.
echo == http_core ==
g++ -std=c++17 -O2 -Wall -Wextra -I protocol -I tests/host ^
  tests/host/http_core_test.cpp ^
  protocol/http_core.c ^
  -o tests/host/http_core_test.exe
if errorlevel 1 (set FAILED=1& goto after_http)
set /a RAN+=1
"%SRC%http_core_test.exe"
if not "%ERRORLEVEL%"=="0" (set FAILED=1& goto after_http)
:after_http

if %DO_GRD%==1 goto grd

if %DO_PARSE%==1 goto parse

:grd
if %DO_GRD%==0 goto after_grd
echo.
echo == guard_sweep ==
g++ -std=c++17 -O2 -Wall -Wextra -I protocol -I tests/host ^
  tests/host/guard_sweep_test.cpp ^
  protocol/cloudlink_core.c ^
  protocol/context_core.c ^
  protocol/harness_core.c ^
  protocol/kb_core.c ^
  protocol/provider_core.c ^
  protocol/proto_codec.c ^
  protocol/sync_core.c ^
  protocol/ui_core.c ^
  protocol/url_core.c ^
  protocol/workflow_core.c ^
  protocol/workspace_core.c ^
  -o tests/host/guard_sweep_test.exe
if errorlevel 1 (set FAILED=1& goto after_grd)
set /a RAN+=1
"%SRC%guard_sweep_test.exe"
if not "%ERRORLEVEL%"=="0" (set FAILED=1& goto after_grd)
:after_grd

if %DO_FZ%==1 goto fz

if %DO_MD%==1 goto md

if %DO_PARSE%==1 goto parse

goto summary

:fz
if %DO_FZ%==0 goto after_fz
echo.
echo == parse_fuzz ==
g++ -std=c++17 -O2 -Wall -Wextra -I protocol -I tests/host ^
  tests/host/parse_fuzz_test.cpp ^
  protocol/backup_core.c ^
  protocol/harness_core.c ^
  protocol/kb_core.c ^
  protocol/sync_core.c ^
  protocol/workflow_core.c ^
  protocol/workspace_core.c ^
  -o tests/host/parse_fuzz_test.exe
if errorlevel 1 (set FAILED=1& goto after_fz)
set /a RAN+=1
"%SRC%parse_fuzz_test.exe"
if not "%ERRORLEVEL%"=="0" (set FAILED=1& goto after_fz)
:after_fz

if %DO_MD%==1 goto md

if %DO_PARSE%==1 goto parse

goto summary

:md
if %DO_MD%==0 goto after_md
echo.
echo == mode_core ==
g++ -std=c++17 -O2 -Wall -Wextra -I protocol -I tests/host ^
  tests/host/mode_core_test.cpp ^
  protocol/mode_core.c ^
  -o tests/host/mode_core_test.exe
if errorlevel 1 (set FAILED=1& goto after_md)
set /a RAN+=1
"%SRC%mode_core_test.exe"
if not "%ERRORLEVEL%"=="0" (set FAILED=1& goto after_md)
:after_md

if %DO_PARSE%==1 goto parse

goto summary

:parse
set /a RAN+=1
where python >nul 2>nul
if errorlevel 1 (echo [parse] python not found, skipping& goto summary)
echo [parse] generating the ClientHello sample
python tests/host/hello_gen.py
if errorlevel 1 (set FAILED=1& goto summary)
echo [parse] building
g++ -std=c++17 -O2 -I tests/host -I include tests/host/test_parse.cpp src/TlsHello.cpp ^
    -o tests/host/test_parse.exe
if errorlevel 1 (set FAILED=1& goto summary)
"%SRC%%PARS%.exe"
if errorlevel 1 set FAILED=1

:summary
echo.
if %FAILED%==0 (
  echo ALL HOST TESTS PASSED (%RAN% suite^(s^))
  exit /b 0
)
echo HOST TESTS FAILED
exit /b 1
