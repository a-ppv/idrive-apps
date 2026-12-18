// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* The unit's software Media SDK (libmfxsw64.so, the same release as its
 * libmfxhw64.so) in place of the hardware one, for decoder_msdk.cpp on a
 * host without the unit's GPU:
 *   - MFXInit and MFXInitEx ask for the software implementation; GPU copy
 *     is dropped.
 *   - MFXVideoCORE_SetHandle with a VA display is accepted and not passed on
 *     (the software library takes no device).
 *   - vaGetDisplayDRM, vaInitialize, vaTerminate and vaErrorStr are
 *     answered here.
 *   - Every other call the decoder makes goes to libmfxsw64.so as it is.
 * The library comes from the loader's path: LD_LIBRARY_PATH names a folder
 * with the unit's libmfxsw64.so and the libva.so.1 it needs. */
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>

#include "mfx/mfxvideo.h"

namespace {

void *lib()
{
    static void *h = nullptr;
    if (!h) {
        h = dlopen("libmfxsw64.so", RTLD_NOW | RTLD_LOCAL);
        if (!h) {
            fprintf(stderr, "msdk_sw: %s\n", dlerror());
            exit(2);
        }
    }
    return h;
}

template <typename F>
F sym(const char *name)
{
    void *p = dlsym(lib(), name);
    if (!p) {
        fprintf(stderr, "msdk_sw: libmfxsw64.so has no %s\n", name);
        exit(2);
    }
    return reinterpret_cast<F>(p);
}

}  // namespace

#define FORWARD(name, params, args)                                  \
    mfxStatus name params                                            \
    {                                                                \
        static auto f = sym<mfxStatus(*) params>(#name);             \
        return f args;                                               \
    }

extern "C" {

typedef void *VADisplay;
typedef int VAStatus;

VADisplay vaGetDisplayDRM(int) { return (VADisplay)lib(); }
VAStatus vaInitialize(VADisplay, int *major, int *minor)
{
    *major = 1;
    *minor = 0;
    return 0;
}
VAStatus vaTerminate(VADisplay) { return 0; }
const char *vaErrorStr(VAStatus) { return "VA error (msdk_sw)"; }

mfxStatus MFXInit(mfxIMPL, mfxVersion *ver, mfxSession *session)
{
    static auto f = sym<mfxStatus (*)(mfxIMPL, mfxVersion *, mfxSession *)>("MFXInit");
    return f(MFX_IMPL_SOFTWARE, ver, session);
}

mfxStatus MFXInitEx(mfxInitParam par, mfxSession *session) { return MFXInit(par.Implementation, &par.Version, session); }

mfxStatus MFXVideoCORE_SetHandle(mfxSession, mfxHandleType, mfxHDL) { return MFX_ERR_NONE; }

FORWARD(MFXClose, (mfxSession s), (s))
FORWARD(MFXVideoCORE_SyncOperation, (mfxSession s, mfxSyncPoint p, mfxU32 w), (s, p, w))
FORWARD(MFXVideoDECODE_DecodeHeader, (mfxSession s, mfxBitstream *b, mfxVideoParam *p), (s, b, p))
FORWARD(MFXVideoDECODE_QueryIOSurf, (mfxSession s, mfxVideoParam *p, mfxFrameAllocRequest *r), (s, p, r))
FORWARD(MFXVideoDECODE_Init, (mfxSession s, mfxVideoParam *p), (s, p))
FORWARD(MFXVideoDECODE_Close, (mfxSession s), (s))
FORWARD(MFXVideoDECODE_DecodeFrameAsync,
        (mfxSession s, mfxBitstream *b, mfxFrameSurface1 *w, mfxFrameSurface1 **o, mfxSyncPoint *p), (s, b, w, o, p))
FORWARD(MFXVideoVPP_QueryIOSurf, (mfxSession s, mfxVideoParam *p, mfxFrameAllocRequest r[2]), (s, p, r))
FORWARD(MFXVideoVPP_Init, (mfxSession s, mfxVideoParam *p), (s, p))
FORWARD(MFXVideoVPP_Reset, (mfxSession s, mfxVideoParam *p), (s, p))
FORWARD(MFXVideoVPP_Close, (mfxSession s), (s))
FORWARD(MFXVideoVPP_RunFrameVPPAsync,
        (mfxSession s, mfxFrameSurface1 *i, mfxFrameSurface1 *o, mfxExtVppAuxData *a, mfxSyncPoint *p), (s, i, o, a, p))

}  // extern "C"
