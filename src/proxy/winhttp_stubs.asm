EXTERN g_winhttp_procs:QWORD

.code

PROXY_STUB MACRO name, idx
PUBLIC name
name PROC
    jmp qword ptr [g_winhttp_procs + idx * 8]
name ENDP
ENDM

PROXY_STUB Proxy_WinHttpAddRequestHeaders, 0
PROXY_STUB Proxy_WinHttpAddRequestHeadersEx, 1
PROXY_STUB Proxy_WinHttpAutoProxySvcMain, 2
PROXY_STUB Proxy_WinHttpCheckPlatform, 3
PROXY_STUB Proxy_WinHttpCloseHandle, 4
PROXY_STUB Proxy_WinHttpConnect, 5
PROXY_STUB Proxy_WinHttpCrackUrl, 6
PROXY_STUB Proxy_WinHttpCreateProxyResolver, 7
PROXY_STUB Proxy_WinHttpCreateUrl, 8
PROXY_STUB Proxy_WinHttpDetectAutoProxyConfigUrl, 9
PROXY_STUB Proxy_WinHttpFreeProxyResult, 10
PROXY_STUB Proxy_WinHttpFreeProxyResultEx, 11
PROXY_STUB Proxy_WinHttpFreeProxySettings, 12
PROXY_STUB Proxy_WinHttpGetDefaultProxyConfiguration, 13
PROXY_STUB Proxy_WinHttpGetIEProxyConfigForCurrentUser, 14
PROXY_STUB Proxy_WinHttpGetProxyForUrl, 15
PROXY_STUB Proxy_WinHttpGetProxyForUrlEx, 16
PROXY_STUB Proxy_WinHttpGetProxyForUrlEx2, 17
PROXY_STUB Proxy_WinHttpGetProxyResult, 18
PROXY_STUB Proxy_WinHttpGetProxyResultEx, 19
PROXY_STUB Proxy_WinHttpGetProxySettingsVersion, 20
PROXY_STUB Proxy_WinHttpOpen, 21
PROXY_STUB Proxy_WinHttpOpenRequest, 22
PROXY_STUB Proxy_WinHttpQueryAuthSchemes, 23
PROXY_STUB Proxy_WinHttpQueryDataAvailable, 24
PROXY_STUB Proxy_WinHttpQueryHeaders, 25
PROXY_STUB Proxy_WinHttpQueryHeadersEx, 26
PROXY_STUB Proxy_WinHttpQueryOption, 27
PROXY_STUB Proxy_WinHttpReadData, 28
PROXY_STUB Proxy_WinHttpReadDataEx, 29
PROXY_STUB Proxy_WinHttpReceiveResponse, 30
PROXY_STUB Proxy_WinHttpResetAutoProxy, 31
PROXY_STUB Proxy_WinHttpSendRequest, 32
PROXY_STUB Proxy_WinHttpSetCredentials, 33
PROXY_STUB Proxy_WinHttpSetDefaultProxyConfiguration, 34
PROXY_STUB Proxy_WinHttpSetOption, 35
PROXY_STUB Proxy_WinHttpSetStatusCallback, 36
PROXY_STUB Proxy_WinHttpSetTimeouts, 37
PROXY_STUB Proxy_WinHttpTimeFromSystemTime, 38
PROXY_STUB Proxy_WinHttpTimeToSystemTime, 39
PROXY_STUB Proxy_WinHttpWebSocketClose, 40
PROXY_STUB Proxy_WinHttpWebSocketCompleteUpgrade, 41
PROXY_STUB Proxy_WinHttpWebSocketReceive, 42
PROXY_STUB Proxy_WinHttpWriteData, 43

END
