// Chime TSF text service — shared constants and identifiers.
#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

// {6E1F9A21-8C4B-4C57-9D0E-1B7C6A9E4F31}
#define CHIME_CLSID_STR L"{6E1F9A21-8C4B-4C57-9D0E-1B7C6A9E4F31}"
extern const CLSID CLSID_ChimeTextService;

// {3B7D2F55-1A46-4C1D-9F8E-2D4A7B6C0E22}
extern const GUID GUID_ChimeProfile;

// Language profile identifier shown in the Windows language bar.
#define CHIME_LANGID 0x0804  // zh-CN
#define CHIME_DESCRIPTION L"Chime 拼音"
#define CHIME_PROFILE_NAME L"Chime"

// Daemon endpoint discovery: %LOCALAPPDATA%\Chime\daemon.json
#define CHIME_DATA_DIR L"Chime"
#define CHIME_ENDPOINT_FILE L"daemon.json"

// Keystroke budget for the synchronous part of a request. The daemon answers the synchronous
// key path in 12-31 ms and reports `pending: true` when the neural rerank is still running, so
// the shell must not wait longer than one frame here.
#define CHIME_WAIT_MS 30

// Maximum candidates the popup can show at once.
#define CHIME_MAX_CANDIDATES 9
