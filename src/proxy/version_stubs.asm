EXTERN g_version_procs:QWORD

.code

PROXY_STUB MACRO name, idx
PUBLIC name
name PROC
    jmp qword ptr [g_version_procs + idx * 8]
name ENDP
ENDM

PROXY_STUB Proxy_GetFileVersionInfoA, 0
PROXY_STUB Proxy_GetFileVersionInfoByHandle, 1
PROXY_STUB Proxy_GetFileVersionInfoExA, 2
PROXY_STUB Proxy_GetFileVersionInfoExW, 3
PROXY_STUB Proxy_GetFileVersionInfoSizeA, 4
PROXY_STUB Proxy_GetFileVersionInfoSizeExA, 5
PROXY_STUB Proxy_GetFileVersionInfoSizeExW, 6
PROXY_STUB Proxy_GetFileVersionInfoSizeW, 7
PROXY_STUB Proxy_GetFileVersionInfoW, 8
PROXY_STUB Proxy_VerFindFileA, 9
PROXY_STUB Proxy_VerFindFileW, 10
PROXY_STUB Proxy_VerInstallFileA, 11
PROXY_STUB Proxy_VerInstallFileW, 12
PROXY_STUB Proxy_VerLanguageNameA, 13
PROXY_STUB Proxy_VerLanguageNameW, 14
PROXY_STUB Proxy_VerQueryValueA, 15
PROXY_STUB Proxy_VerQueryValueW, 16

END
