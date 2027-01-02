// SPDX-License-Identifier: GPL-3.0-only
#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>

// Android packages Qt's OpenSSL 3 with the _3 suffix. Only redirect
// NativeAOT's OpenSSL lookup, never load Android's private BoringSSL.
void *__real_dlopen(const char *, int);
void *__wrap_dlopen(const char *name, int flags) {
    if (name && (!strcmp(name, "libssl.so.3") || !strcmp(name, "libssl.so"))) {
        setenv("SSL_CERT_DIR", "/system/etc/security/cacerts", 0);
        return __real_dlopen("libssl_3.so", flags);
    }
    return __real_dlopen(name, flags);
}
