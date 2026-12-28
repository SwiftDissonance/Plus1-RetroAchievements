/* EventToken.h for the Zig (mingw-w64) build: WebView2.h includes it, and mingw-w64's headers
   do not have it. EventRegistrationToken is the handle WebView2's add_/remove_ event calls use. */
#pragma once
typedef struct EventRegistrationToken { __int64 value; } EventRegistrationToken;
