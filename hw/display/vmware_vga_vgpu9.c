/*

 QEMU VMware Super Video Graphics Array 2 [SVGA-II]

 Copyright (c) 2026 QEMU VMVGA (https://github.com/qemus/qemu-vmvga)

 Permission is hereby granted, free of charge, to any person obtaining a copy
 of this software and associated documentation files (the "Software"), to deal
 in the Software without restriction, including without limitation the rights
 to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 copies of the Software, and to permit persons to whom the Software is
 furnished to do so, subject to the following conditions:

 The above copyright notice and this permission notice shall be included in
 all copies or substantial portions of the Software.

 THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 THE SOFTWARE.

*/

#include "include/vmware_vga_vgpu9.h"
#include "include/vmware_vga_video.h"
#ifdef VMSVGA3D_D3D9_RUNTIME_INTEGRATION
#include "qemu/perf-stats.h"
#include "qemu/y2kbox-diag-log.h"
#if defined(__SSE2__) && defined(__x86_64__)
#include <emmintrin.h>
#endif
#endif

#include <math.h>
#include <string.h>

/* D3D9 ABI values used by the protocol translator. */
enum {
    D3D9_FMT_UNKNOWN = 0,
    D3D9_FMT_A8R8G8B8 = 21,
    D3D9_FMT_X8R8G8B8 = 22,
    D3D9_FMT_R5G6B5 = 23,
    D3D9_FMT_X1R5G5B5 = 24,
    D3D9_FMT_A1R5G5B5 = 25,
    D3D9_FMT_A4R4G4B4 = 26,
    D3D9_FMT_A8 = 28,
    D3D9_FMT_A8B8G8R8 = 32,
    D3D9_FMT_G16R16 = 34,
    D3D9_FMT_A2R10G10B10 = 35,
    D3D9_FMT_A16B16G16R16 = 36,
    D3D9_FMT_L8 = 50,
    D3D9_FMT_A8L8 = 51,
    D3D9_FMT_A4L4 = 52,
    D3D9_FMT_V8U8 = 60,
    D3D9_FMT_L6V5U5 = 61,
    D3D9_FMT_X8L8V8U8 = 62,
    D3D9_FMT_Q8W8V8U8 = 63,
    D3D9_FMT_V16U16 = 64,
    D3D9_FMT_A2W10V10U10 = 67,
    D3D9_FMT_D32 = 71,
    D3D9_FMT_D15S1 = 73,
    D3D9_FMT_D24S8 = 75,
    D3D9_FMT_D24X8 = 77,
    D3D9_FMT_D16 = 80,
    D3D9_FMT_L16 = 81,
    D3D9_FMT_D24FS8 = 83,
    D3D9_FMT_R16F = 111,
    D3D9_FMT_G16R16F = 112,
    D3D9_FMT_A16B16G16R16F = 113,
    D3D9_FMT_R32F = 114,
    D3D9_FMT_G32R32F = 115,
    D3D9_FMT_A32B32G32R32F = 116,
    D3D9_FMT_CXV8U8 = 117,
};

enum {
    D3D9_RTYPE_SURFACE = 1,
    D3D9_RTYPE_TEXTURE = 3,
    D3D9_RTYPE_VOLUME_TEXTURE = 4,
    D3D9_RTYPE_CUBE_TEXTURE = 5,
    D3D9_RTYPE_VERTEX_BUFFER = 6,
    D3D9_RTYPE_INDEX_BUFFER = 7,
};

enum {
    D3D9_USAGE_RENDERTARGET = 0x00000001u,
    D3D9_USAGE_DEPTHSTENCIL = 0x00000002u,
    D3D9_USAGE_WRITEONLY = 0x00000008u,
    D3D9_USAGE_DYNAMIC = 0x00000200u,
    D3D9_USAGE_AUTOGENMIPMAP = 0x00000400u,
};

enum {
    D3D9_POOL_DEFAULT = 0,
    D3D9_POOL_SYSTEMMEM = 2,
    D3D9_FMT_INDEX16 = 101,
    D3D9_FMT_INDEX32 = 102,
};

enum {
    D3D9_RS_ZENABLE = 7,
    D3D9_RS_FILLMODE = 8,
    D3D9_RS_SHADEMODE = 9,
    D3D9_RS_ZWRITEENABLE = 14,
    D3D9_RS_ALPHATESTENABLE = 15,
    D3D9_RS_LASTPIXEL = 16,
    D3D9_RS_SRCBLEND = 19,
    D3D9_RS_DESTBLEND = 20,
    D3D9_RS_CULLMODE = 22,
    D3D9_RS_ZFUNC = 23,
    D3D9_RS_ALPHAREF = 24,
    D3D9_RS_ALPHAFUNC = 25,
    D3D9_RS_DITHERENABLE = 26,
    D3D9_RS_ALPHABLENDENABLE = 27,
    D3D9_RS_FOGENABLE = 28,
    D3D9_RS_SPECULARENABLE = 29,
    D3D9_RS_FOGCOLOR = 34,
    D3D9_RS_FOGTABLEMODE = 35,
    D3D9_RS_FOGSTART = 36,
    D3D9_RS_FOGEND = 37,
    D3D9_RS_FOGDENSITY = 38,
    D3D9_RS_RANGEFOGENABLE = 48,
    D3D9_RS_STENCILENABLE = 52,
    D3D9_RS_STENCILFAIL = 53,
    D3D9_RS_STENCILZFAIL = 54,
    D3D9_RS_STENCILPASS = 55,
    D3D9_RS_STENCILFUNC = 56,
    D3D9_RS_STENCILREF = 57,
    D3D9_RS_STENCILMASK = 58,
    D3D9_RS_STENCILWRITEMASK = 59,
    D3D9_RS_TEXTUREFACTOR = 60,
    D3D9_RS_WRAP0 = 128,
    D3D9_RS_CLIPPING = 136,
    D3D9_RS_LIGHTING = 137,
    D3D9_RS_AMBIENT = 139,
    D3D9_RS_FOGVERTEXMODE = 140,
    D3D9_RS_COLORVERTEX = 141,
    D3D9_RS_LOCALVIEWER = 142,
    D3D9_RS_NORMALIZENORMALS = 143,
    D3D9_RS_DIFFUSEMATERIALSOURCE = 145,
    D3D9_RS_SPECULARMATERIALSOURCE = 146,
    D3D9_RS_AMBIENTMATERIALSOURCE = 147,
    D3D9_RS_EMISSIVEMATERIALSOURCE = 148,
    D3D9_RS_VERTEXBLEND = 151,
    D3D9_RS_CLIPPLANEENABLE = 152,
    D3D9_RS_POINTSIZE = 154,
    D3D9_RS_POINTSIZE_MIN = 155,
    D3D9_RS_POINTSPRITEENABLE = 156,
    D3D9_RS_POINTSCALEENABLE = 157,
    D3D9_RS_POINTSCALE_A = 158,
    D3D9_RS_POINTSCALE_B = 159,
    D3D9_RS_POINTSCALE_C = 160,
    D3D9_RS_MULTISAMPLEANTIALIAS = 161,
    D3D9_RS_MULTISAMPLEMASK = 162,
    D3D9_RS_POINTSIZE_MAX = 166,
    D3D9_RS_INDEXEDVERTEXBLENDENABLE = 167,
    D3D9_RS_COLORWRITEENABLE = 168,
    D3D9_RS_TWEENFACTOR = 170,
    D3D9_RS_BLENDOP = 171,
    D3D9_RS_SCISSORTESTENABLE = 174,
    D3D9_RS_SLOPESCALEDEPTHBIAS = 175,
    D3D9_RS_ANTIALIASEDLINEENABLE = 176,
    D3D9_RS_TWOSIDEDSTENCILMODE = 185,
    D3D9_RS_CCW_STENCILFAIL = 186,
    D3D9_RS_CCW_STENCILZFAIL = 187,
    D3D9_RS_CCW_STENCILPASS = 188,
    D3D9_RS_CCW_STENCILFUNC = 189,
    D3D9_RS_COLORWRITEENABLE1 = 190,
    D3D9_RS_COLORWRITEENABLE2 = 191,
    D3D9_RS_COLORWRITEENABLE3 = 192,
    D3D9_RS_BLENDFACTOR = 193,
    D3D9_RS_DEPTHBIAS = 195,
    D3D9_RS_WRAP8 = 198,
    D3D9_RS_SEPARATEALPHABLENDENABLE = 206,
    D3D9_RS_SRCBLENDALPHA = 207,
    D3D9_RS_DESTBLENDALPHA = 208,
    D3D9_RS_BLENDOPALPHA = 209,
};

enum {
    D3D9_TSS_COLOROP = 1,
    D3D9_TSS_COLORARG1 = 2,
    D3D9_TSS_COLORARG2 = 3,
    D3D9_TSS_ALPHAOP = 4,
    D3D9_TSS_ALPHAARG1 = 5,
    D3D9_TSS_ALPHAARG2 = 6,
    D3D9_TSS_BUMPENVMAT00 = 7,
    D3D9_TSS_BUMPENVMAT01 = 8,
    D3D9_TSS_BUMPENVMAT10 = 9,
    D3D9_TSS_BUMPENVMAT11 = 10,
    D3D9_TSS_TEXCOORDINDEX = 11,
    D3D9_TSS_BUMPENVLSCALE = 22,
    D3D9_TSS_BUMPENVLOFFSET = 23,
    D3D9_TSS_TEXTURETRANSFORMFLAGS = 24,
    D3D9_TSS_COLORARG0 = 26,
    D3D9_TSS_ALPHAARG0 = 27,
    D3D9_TSS_CONSTANT = 32,
};

enum {
    D3D9_SAMP_ADDRESSU = 1,
    D3D9_SAMP_ADDRESSV = 2,
    D3D9_SAMP_ADDRESSW = 3,
    D3D9_SAMP_BORDERCOLOR = 4,
    D3D9_SAMP_MAGFILTER = 5,
    D3D9_SAMP_MINFILTER = 6,
    D3D9_SAMP_MIPFILTER = 7,
    D3D9_SAMP_MIPMAPLODBIAS = 8,
    D3D9_SAMP_MAXMIPLEVEL = 9,
    D3D9_SAMP_MAXANISOTROPY = 10,
    D3D9_SAMP_SRGBTEXTURE = 11,
};

enum {
    D3D9_TOP_DISABLE = 1,
    D3D9_TOP_SELECTARG1 = 2,
    D3D9_TOP_SELECTARG2 = 3,
    D3D9_TOP_MODULATE = 4,
    D3D9_TOP_MODULATE2X = 5,
    D3D9_TOP_MODULATE4X = 6,
    D3D9_TOP_ADD = 7,
    D3D9_TOP_ADDSIGNED = 8,
    D3D9_TOP_ADDSIGNED2X = 9,
    D3D9_TOP_SUBTRACT = 10,
    D3D9_TOP_ADDSMOOTH = 11,
    D3D9_TOP_BLENDDIFFUSEALPHA = 12,
    D3D9_TOP_BLENDTEXTUREALPHA = 13,
    D3D9_TOP_BLENDFACTORALPHA = 14,
    D3D9_TOP_BLENDTEXTUREALPHAPM = 15,
    D3D9_TOP_BLENDCURRENTALPHA = 16,
    D3D9_TOP_PREMODULATE = 17,
    D3D9_TOP_MODULATEALPHA_ADDCOLOR = 18,
    D3D9_TOP_MODULATECOLOR_ADDALPHA = 19,
    D3D9_TOP_MODULATEINVALPHA_ADDCOLOR = 20,
    D3D9_TOP_MODULATEINVCOLOR_ADDALPHA = 21,
    D3D9_TOP_BUMPENVMAP = 22,
    D3D9_TOP_BUMPENVMAPLUMINANCE = 23,
    D3D9_TOP_DOTPRODUCT3 = 24,
    D3D9_TOP_MULTIPLYADD = 25,
    D3D9_TOP_LERP = 26,
};

enum {
    D3D9_TA_DIFFUSE = 0,
    D3D9_TA_CURRENT = 1,
    D3D9_TA_TEXTURE = 2,
    D3D9_TA_TFACTOR = 3,
    D3D9_TA_SPECULAR = 4,
    D3D9_TA_CONSTANT = 6,
    D3D9_TA_COMPLEMENT = 0x10u,
    D3D9_TA_ALPHAREPLICATE = 0x20u,
};

enum {
    D3D9_TADDRESS_WRAP = 1,
    D3D9_TADDRESS_MIRROR = 2,
    D3D9_TADDRESS_CLAMP = 3,
    D3D9_TADDRESS_BORDER = 4,
    D3D9_TADDRESS_MIRRORONCE = 5,
};

enum {
    D3D9_TEXF_NONE = 0,
    D3D9_TEXF_POINT = 1,
    D3D9_TEXF_LINEAR = 2,
    D3D9_TEXF_ANISOTROPIC = 3,
    D3D9_TEXF_PYRAMIDALQUAD = 6,
    D3D9_TEXF_GAUSSIANQUAD = 7,
};

enum {
    D3D9_TCI_PASSTHRU = 0x00000000u,
    D3D9_TCI_CAMERASPACENORMAL = 0x00010000u,
    D3D9_TCI_CAMERASPACEPOSITION = 0x00020000u,
    D3D9_TCI_CAMERASPACEREFLECTIONVECTOR = 0x00030000u,
    D3D9_TCI_SPHEREMAP = 0x00040000u,
    D3D9_TCI_MASK = 0x000f0000u,
};

enum {
    D3D9_TTFF_DISABLE = 0,
    D3D9_TTFF_COUNT1 = 1,
    D3D9_TTFF_COUNT2 = 2,
    D3D9_TTFF_COUNT3 = 3,
    D3D9_TTFF_COUNT4 = 4,
    D3D9_TTFF_PROJECTED = 256,
};

enum {
    D3D9_BLEND_ZERO = 1,
    D3D9_BLEND_ONE = 2,
    D3D9_BLEND_BLENDFACTOR = 14,
    D3D9_BLEND_INVBLENDFACTOR = 15,
    D3D9_CULL_NONE = 1,
    D3D9_CULL_CW = 2,
    D3D9_CULL_CCW = 3,
    D3D9_FOG_NONE = 0,
    D3D9_FOG_EXP = 1,
    D3D9_FOG_EXP2 = 2,
    D3D9_FOG_LINEAR = 3,
    D3D9_FILL_POINT = 1,
    D3D9_FILL_WIREFRAME = 2,
    D3D9_FILL_SOLID = 3,
    D3D9_LIGHT_POINT = 1,
    D3D9_LIGHT_SPOT = 2,
    D3D9_LIGHT_DIRECTIONAL = 3,
    D3D9_PT_POINTLIST = 1,
    D3D9_PT_LINELIST = 2,
    D3D9_PT_LINESTRIP = 3,
    D3D9_PT_TRIANGLELIST = 4,
    D3D9_PT_TRIANGLESTRIP = 5,
    D3D9_PT_TRIANGLEFAN = 6,
    D3D9_CLEAR_TARGET = 1,
    D3D9_CLEAR_ZBUFFER = 2,
    D3D9_CLEAR_STENCIL = 4,
};

#define D3D9_TS_VIEW 2u
#define D3D9_TS_PROJECTION 3u
#define D3D9_TS_TEXTURE0 16u
#define D3D9_TS_WORLD0 256u

static const uint32_t vmsvga3d_d3d9_format_map[SVGA3D_FORMAT_MAX] = {
      [SVGA3D_X8R8G8B8] = D3D9_FMT_X8R8G8B8,
      [SVGA3D_A8R8G8B8] = D3D9_FMT_A8R8G8B8,
      [SVGA3D_R5G6B5] = D3D9_FMT_R5G6B5,
      [SVGA3D_X1R5G5B5] = D3D9_FMT_X1R5G5B5,
      [SVGA3D_A1R5G5B5] = D3D9_FMT_A1R5G5B5,
      [SVGA3D_A4R4G4B4] = D3D9_FMT_A4R4G4B4,
      [SVGA3D_Z_D32] = D3D9_FMT_D32,
      [SVGA3D_Z_D16] = D3D9_FMT_D16,
      [SVGA3D_Z_D24S8] = D3D9_FMT_D24S8,
      [SVGA3D_Z_D15S1] = D3D9_FMT_D15S1,
      [SVGA3D_LUMINANCE8] = D3D9_FMT_L8,
      [SVGA3D_LUMINANCE4_ALPHA4] = D3D9_FMT_A4L4,
      [SVGA3D_LUMINANCE16] = D3D9_FMT_L16,
      [SVGA3D_LUMINANCE8_ALPHA8] = D3D9_FMT_A8L8,
      [SVGA3D_DXT1] = VMSVGA3D_D3D9_MAKE_FOURCC('D', 'X', 'T', '1'),
      [SVGA3D_DXT2] = VMSVGA3D_D3D9_MAKE_FOURCC('D', 'X', 'T', '2'),
      [SVGA3D_DXT3] = VMSVGA3D_D3D9_MAKE_FOURCC('D', 'X', 'T', '3'),
      [SVGA3D_DXT4] = VMSVGA3D_D3D9_MAKE_FOURCC('D', 'X', 'T', '4'),
      [SVGA3D_DXT5] = VMSVGA3D_D3D9_MAKE_FOURCC('D', 'X', 'T', '5'),
      [SVGA3D_BUMPU8V8] = D3D9_FMT_V8U8,
      [SVGA3D_BUMPL6V5U5] = D3D9_FMT_L6V5U5,
      [SVGA3D_BUMPX8L8V8U8] = D3D9_FMT_X8L8V8U8,
      [SVGA3D_ARGB_S10E5] = D3D9_FMT_A16B16G16R16F,
      [SVGA3D_ARGB_S23E8] = D3D9_FMT_A32B32G32R32F,
      [SVGA3D_A2R10G10B10] = D3D9_FMT_A2R10G10B10,
      [SVGA3D_V8U8] = D3D9_FMT_V8U8,
      [SVGA3D_Q8W8V8U8] = D3D9_FMT_Q8W8V8U8,
      [SVGA3D_CxV8U8] = D3D9_FMT_CXV8U8,
      [SVGA3D_X8L8V8U8] = D3D9_FMT_X8L8V8U8,
      [SVGA3D_A2W10V10U10] = D3D9_FMT_A2W10V10U10,
      [SVGA3D_ALPHA8] = D3D9_FMT_A8,
      [SVGA3D_R_S10E5] = D3D9_FMT_R16F,
      [SVGA3D_R_S23E8] = D3D9_FMT_R32F,
      [SVGA3D_RG_S10E5] = D3D9_FMT_G16R16F,
      [SVGA3D_RG_S23E8] = D3D9_FMT_G32R32F,
      [SVGA3D_Z_D24X8] = D3D9_FMT_D24X8,
      [SVGA3D_V16U16] = D3D9_FMT_V16U16,
      [SVGA3D_G16R16] = D3D9_FMT_G16R16,
      [SVGA3D_A16B16G16R16] = D3D9_FMT_A16B16G16R16,
      [SVGA3D_UYVY] = VMSVGA3D_D3D9_MAKE_FOURCC('U', 'Y', 'V', 'Y'),
      [SVGA3D_YUY2] = VMSVGA3D_D3D9_MAKE_FOURCC('Y', 'U', 'Y', '2'),
      [SVGA3D_NV12] = VMSVGA3D_D3D9_MAKE_FOURCC('N', 'V', '1', '2'),
      [SVGA3D_ATI1] = VMSVGA3D_D3D9_MAKE_FOURCC('A', 'T', 'I', '1'),
      [SVGA3D_ATI2] = VMSVGA3D_D3D9_MAKE_FOURCC('A', 'T', 'I', '2'),
      [SVGA3D_YV12] = VMSVGA3D_D3D9_MAKE_FOURCC('Y', 'V', '1', '2'),
      [SVGA3D_AYUV] = D3D9_FMT_UNKNOWN,
      [SVGA3D_R8G8B8A8_UNORM] = D3D9_FMT_A8B8G8R8,
      [SVGA3D_Z_DF16] = VMSVGA3D_D3D9_MAKE_FOURCC('D', 'F', '1', '6'),
      [SVGA3D_Z_DF24] = VMSVGA3D_D3D9_MAKE_FOURCC('D', 'F', '2', '4'),
      [SVGA3D_Z_D24S8_INT] = D3D9_FMT_D24S8,
      [SVGA3D_R8G8B8A8_SNORM] = D3D9_FMT_Q8W8V8U8,
      [SVGA3D_R16G16_UNORM] = D3D9_FMT_G16R16,
};

typedef struct vmsvga3d_d3d9_direct_render_state_s {
    uint16_t state;
    uint16_t d3d_state;
} VMSVGA3DD3D9DirectRenderState;

static const VMSVGA3DD3D9DirectRenderState vmsvga3d_d3d9_render_map[] = {
      {SVGA3D_RS_ZENABLE, D3D9_RS_ZENABLE},
      {SVGA3D_RS_ZWRITEENABLE, D3D9_RS_ZWRITEENABLE},
      {SVGA3D_RS_ALPHATESTENABLE, D3D9_RS_ALPHATESTENABLE},
      {SVGA3D_RS_DITHERENABLE, D3D9_RS_DITHERENABLE},
      {SVGA3D_RS_BLENDENABLE, D3D9_RS_ALPHABLENDENABLE},
      {SVGA3D_RS_FOGENABLE, D3D9_RS_FOGENABLE},
      {SVGA3D_RS_SPECULARENABLE, D3D9_RS_SPECULARENABLE},
      {SVGA3D_RS_STENCILENABLE, D3D9_RS_STENCILENABLE},
      {SVGA3D_RS_LIGHTINGENABLE, D3D9_RS_LIGHTING},
      {SVGA3D_RS_NORMALIZENORMALS, D3D9_RS_NORMALIZENORMALS},
      {SVGA3D_RS_POINTSPRITEENABLE, D3D9_RS_POINTSPRITEENABLE},
      {SVGA3D_RS_POINTSCALEENABLE, D3D9_RS_POINTSCALEENABLE},
      {SVGA3D_RS_STENCILREF, D3D9_RS_STENCILREF},
      {SVGA3D_RS_STENCILMASK, D3D9_RS_STENCILMASK},
      {SVGA3D_RS_STENCILWRITEMASK, D3D9_RS_STENCILWRITEMASK},
      {SVGA3D_RS_FOGSTART, D3D9_RS_FOGSTART},
      {SVGA3D_RS_FOGEND, D3D9_RS_FOGEND},
      {SVGA3D_RS_FOGDENSITY, D3D9_RS_FOGDENSITY},
      {SVGA3D_RS_POINTSIZE, D3D9_RS_POINTSIZE},
      {SVGA3D_RS_POINTSIZEMIN, D3D9_RS_POINTSIZE_MIN},
      {SVGA3D_RS_POINTSIZEMAX, D3D9_RS_POINTSIZE_MAX},
      {SVGA3D_RS_POINTSCALE_A, D3D9_RS_POINTSCALE_A},
      {SVGA3D_RS_POINTSCALE_B, D3D9_RS_POINTSCALE_B},
      {SVGA3D_RS_POINTSCALE_C, D3D9_RS_POINTSCALE_C},
      {SVGA3D_RS_FOGCOLOR, D3D9_RS_FOGCOLOR},
      {SVGA3D_RS_AMBIENT, D3D9_RS_AMBIENT},
      {SVGA3D_RS_CLIPPLANEENABLE, D3D9_RS_CLIPPLANEENABLE},
      {SVGA3D_RS_SHADEMODE, D3D9_RS_SHADEMODE},
      {SVGA3D_RS_BLENDEQUATION, D3D9_RS_BLENDOP},
      {SVGA3D_RS_ZFUNC, D3D9_RS_ZFUNC},
      {SVGA3D_RS_ALPHAFUNC, D3D9_RS_ALPHAFUNC},
      {SVGA3D_RS_STENCILFUNC, D3D9_RS_STENCILFUNC},
      {SVGA3D_RS_STENCILFAIL, D3D9_RS_STENCILFAIL},
      {SVGA3D_RS_STENCILZFAIL, D3D9_RS_STENCILZFAIL},
      {SVGA3D_RS_STENCILPASS, D3D9_RS_STENCILPASS},
      {SVGA3D_RS_RANGEFOGENABLE, D3D9_RS_RANGEFOGENABLE},
      {SVGA3D_RS_COLORWRITEENABLE, D3D9_RS_COLORWRITEENABLE},
      {SVGA3D_RS_VERTEXMATERIALENABLE, D3D9_RS_COLORVERTEX},
      {SVGA3D_RS_DIFFUSEMATERIALSOURCE, D3D9_RS_DIFFUSEMATERIALSOURCE},
      {SVGA3D_RS_SPECULARMATERIALSOURCE, D3D9_RS_SPECULARMATERIALSOURCE},
      {SVGA3D_RS_AMBIENTMATERIALSOURCE, D3D9_RS_AMBIENTMATERIALSOURCE},
      {SVGA3D_RS_EMISSIVEMATERIALSOURCE, D3D9_RS_EMISSIVEMATERIALSOURCE},
      {SVGA3D_RS_TEXTUREFACTOR, D3D9_RS_TEXTUREFACTOR},
      {SVGA3D_RS_LOCALVIEWER, D3D9_RS_LOCALVIEWER},
      {SVGA3D_RS_SCISSORTESTENABLE, D3D9_RS_SCISSORTESTENABLE},
      {SVGA3D_RS_BLENDCOLOR, D3D9_RS_BLENDFACTOR},
      {SVGA3D_RS_STENCILENABLE2SIDED, D3D9_RS_TWOSIDEDSTENCILMODE},
      {SVGA3D_RS_CCWSTENCILFUNC, D3D9_RS_CCW_STENCILFUNC},
      {SVGA3D_RS_CCWSTENCILFAIL, D3D9_RS_CCW_STENCILFAIL},
      {SVGA3D_RS_CCWSTENCILZFAIL, D3D9_RS_CCW_STENCILZFAIL},
      {SVGA3D_RS_CCWSTENCILPASS, D3D9_RS_CCW_STENCILPASS},
      {SVGA3D_RS_VERTEXBLEND, D3D9_RS_VERTEXBLEND},
      {SVGA3D_RS_SLOPESCALEDEPTHBIAS, D3D9_RS_SLOPESCALEDEPTHBIAS},
      {SVGA3D_RS_DEPTHBIAS, D3D9_RS_DEPTHBIAS},
      {SVGA3D_RS_LASTPIXEL, D3D9_RS_LASTPIXEL},
      {SVGA3D_RS_CLIPPING, D3D9_RS_CLIPPING},
      {SVGA3D_RS_MULTISAMPLEANTIALIAS, D3D9_RS_MULTISAMPLEANTIALIAS},
      {SVGA3D_RS_MULTISAMPLEMASK, D3D9_RS_MULTISAMPLEMASK},
      {SVGA3D_RS_INDEXEDVERTEXBLENDENABLE, D3D9_RS_INDEXEDVERTEXBLENDENABLE},
      {SVGA3D_RS_TWEENFACTOR, D3D9_RS_TWEENFACTOR},
      {SVGA3D_RS_ANTIALIASEDLINEENABLE, D3D9_RS_ANTIALIASEDLINEENABLE},
      {SVGA3D_RS_COLORWRITEENABLE1, D3D9_RS_COLORWRITEENABLE1},
      {SVGA3D_RS_COLORWRITEENABLE2, D3D9_RS_COLORWRITEENABLE2},
      {SVGA3D_RS_COLORWRITEENABLE3, D3D9_RS_COLORWRITEENABLE3},
      {SVGA3D_RS_SEPARATEALPHABLENDENABLE, D3D9_RS_SEPARATEALPHABLENDENABLE},
      {SVGA3D_RS_BLENDEQUATIONALPHA, D3D9_RS_BLENDOPALPHA},
};

static bool vmsvga3d_d3d9_direct_render_state(uint32_t state,
                                               uint32_t *d3d_state)
{
    uint32_t i;

    for (i = 0; i < sizeof(vmsvga3d_d3d9_render_map) /
                            sizeof(vmsvga3d_d3d9_render_map[0]);
         i++) {
        if (vmsvga3d_d3d9_render_map[i].state == state) {
            *d3d_state = vmsvga3d_d3d9_render_map[i].d3d_state;
            return true;
        }
    }

    if (state >= SVGA3D_RS_WRAP0 && state <= SVGA3D_RS_WRAP7) {
        *d3d_state = D3D9_RS_WRAP0 + state - SVGA3D_RS_WRAP0;
        return true;
    }

    if (state >= SVGA3D_RS_WRAP8 && state <= SVGA3D_RS_WRAP15) {
        *d3d_state = D3D9_RS_WRAP8 + state - SVGA3D_RS_WRAP8;
        return true;
    }

    return false;
}

static uint32_t vmsvga3d_d3d9_blend(uint32_t value, uint32_t fallback)
{
    if (value >= SVGA3D_BLENDOP_ZERO && value <= SVGA3D_BLENDOP_SRCALPHASAT) {
        return value;
    }

    if (value == SVGA3D_BLENDOP_BLENDFACTOR) {
        return D3D9_BLEND_BLENDFACTOR;
    }

    if (value == SVGA3D_BLENDOP_INVBLENDFACTOR) {
        return D3D9_BLEND_INVBLENDFACTOR;
    }

    return fallback;
}

static bool vmsvga3d_d3d9_render_state_ignored(uint32_t state)
{
    switch (state) {
    case SVGA3D_RS_LINEPATTERN:
    case SVGA3D_RS_FRONTWINDING:
    case SVGA3D_RS_COORDINATETYPE:
    case SVGA3D_RS_ZBIAS:
    case SVGA3D_RS_OUTPUTGAMMA:
    case SVGA3D_RS_ZVISIBLE:
    case SVGA3D_RS_TRANSPARENCYANTIALIAS:
    case SVGA3D_RS_LINEWIDTH:
        return true;
    default:
        return false;
    }
}

static uint32_t vmsvga3d_d3d9_texture_combiner(uint32_t value)
{
    static const uint8_t map[SVGA3D_TC_MAX] = {
          [SVGA3D_TC_DISABLE] = D3D9_TOP_DISABLE,
          [SVGA3D_TC_SELECTARG1] = D3D9_TOP_SELECTARG1,
          [SVGA3D_TC_SELECTARG2] = D3D9_TOP_SELECTARG2,
          [SVGA3D_TC_MODULATE] = D3D9_TOP_MODULATE,
          [SVGA3D_TC_ADD] = D3D9_TOP_ADD,
          [SVGA3D_TC_ADDSIGNED] = D3D9_TOP_ADDSIGNED,
          [SVGA3D_TC_SUBTRACT] = D3D9_TOP_SUBTRACT,
          [SVGA3D_TC_BLENDTEXTUREALPHA] = D3D9_TOP_BLENDTEXTUREALPHA,
          [SVGA3D_TC_BLENDDIFFUSEALPHA] = D3D9_TOP_BLENDDIFFUSEALPHA,
          [SVGA3D_TC_BLENDCURRENTALPHA] = D3D9_TOP_BLENDCURRENTALPHA,
          [SVGA3D_TC_BLENDFACTORALPHA] = D3D9_TOP_BLENDFACTORALPHA,
          [SVGA3D_TC_MODULATE2X] = D3D9_TOP_MODULATE2X,
          [SVGA3D_TC_MODULATE4X] = D3D9_TOP_MODULATE4X,
          [SVGA3D_TC_DSDT] = D3D9_TOP_BUMPENVMAP,
          [SVGA3D_TC_DOTPRODUCT3] = D3D9_TOP_DOTPRODUCT3,
          [SVGA3D_TC_BLENDTEXTUREALPHAPM] = D3D9_TOP_BLENDTEXTUREALPHAPM,
          [SVGA3D_TC_ADDSIGNED2X] = D3D9_TOP_ADDSIGNED2X,
          [SVGA3D_TC_ADDSMOOTH] = D3D9_TOP_ADDSMOOTH,
          [SVGA3D_TC_PREMODULATE] = D3D9_TOP_PREMODULATE,
          [SVGA3D_TC_MODULATEALPHA_ADDCOLOR] = D3D9_TOP_MODULATEALPHA_ADDCOLOR,
          [SVGA3D_TC_MODULATECOLOR_ADDALPHA] = D3D9_TOP_MODULATECOLOR_ADDALPHA,
          [SVGA3D_TC_MODULATEINVALPHA_ADDCOLOR] =
              D3D9_TOP_MODULATEINVALPHA_ADDCOLOR,
          [SVGA3D_TC_MODULATEINVCOLOR_ADDALPHA] =
              D3D9_TOP_MODULATEINVCOLOR_ADDALPHA,
          [SVGA3D_TC_BUMPENVMAPLUMINANCE] = D3D9_TOP_BUMPENVMAPLUMINANCE,
          [SVGA3D_TC_MULTIPLYADD] = D3D9_TOP_MULTIPLYADD,
          [SVGA3D_TC_LERP] = D3D9_TOP_LERP,
    };

    if (value >= SVGA3D_TC_MAX || map[value] == 0) {
        return D3D9_TOP_DISABLE;
    }

    return map[value];
}

static uint32_t vmsvga3d_d3d9_texture_arg(uint32_t value)
{
    uint32_t result;

    switch (value & ((1u << SVGA3D_TM_MASK_LEN) - 1u)) {
    case SVGA3D_TA_TFACTOR:
        result = D3D9_TA_TFACTOR;
        break;
    case SVGA3D_TA_CONSTANT:
        result = D3D9_TA_CONSTANT;
        break;
    case SVGA3D_TA_PREVIOUS:
        result = D3D9_TA_CURRENT;
        break;
    case SVGA3D_TA_DIFFUSE:
        result = D3D9_TA_DIFFUSE;
        break;
    case SVGA3D_TA_TEXTURE:
        result = D3D9_TA_TEXTURE;
        break;
    case SVGA3D_TA_SPECULAR:
        result = D3D9_TA_SPECULAR;
        break;
    default:
        result = D3D9_TA_DIFFUSE;
        break;
    }

    if (value & SVGA3D_TM_ALPHA) {
        result |= D3D9_TA_ALPHAREPLICATE;
    }
    if (value & SVGA3D_TM_ONE_MINUS) {
        result |= D3D9_TA_COMPLEMENT;
    }
    return result;
}

static uint32_t vmsvga3d_d3d9_texture_transform(uint32_t value)
{
    uint32_t result;

    if (value & SVGA3D_TEX_TRANSFORM_Q) {
        result = D3D9_TTFF_COUNT4;
    } else if (value & SVGA3D_TEX_TRANSFORM_R) {
        result = D3D9_TTFF_COUNT3;
    } else if (value & SVGA3D_TEX_TRANSFORM_T) {
        result = D3D9_TTFF_COUNT2;
    } else if (value & SVGA3D_TEX_TRANSFORM_S) {
        result = D3D9_TTFF_COUNT1;
    } else {
        result = D3D9_TTFF_DISABLE;
    }

    if (value & SVGA3D_TEX_PROJECTED) {
        result |= D3D9_TTFF_PROJECTED;
    }
    return result;
}

static uint32_t vmsvga3d_d3d9_texture_address(uint32_t value)
{
    switch (value) {
    case SVGA3D_TEX_ADDRESS_WRAP:
        return D3D9_TADDRESS_WRAP;
    case SVGA3D_TEX_ADDRESS_MIRROR:
        return D3D9_TADDRESS_MIRROR;
    case SVGA3D_TEX_ADDRESS_CLAMP:
    case SVGA3D_TEX_ADDRESS_EDGE:
        return D3D9_TADDRESS_CLAMP;
    case SVGA3D_TEX_ADDRESS_BORDER:
        return D3D9_TADDRESS_BORDER;
    case SVGA3D_TEX_ADDRESS_MIRRORONCE:
        return D3D9_TADDRESS_MIRRORONCE;
    default:
        return D3D9_TADDRESS_WRAP;
    }
}

static uint32_t vmsvga3d_d3d9_sampler_filter(uint32_t value)
{
    switch (value) {
    case SVGA3D_TEX_FILTER_NONE:
        return D3D9_TEXF_NONE;
    case SVGA3D_TEX_FILTER_NEAREST:
        return D3D9_TEXF_POINT;
    case SVGA3D_TEX_FILTER_LINEAR:
    case SVGA3D_TEX_FILTER_FLATCUBIC:
    case SVGA3D_TEX_FILTER_GAUSSIANCUBIC:
        return D3D9_TEXF_LINEAR;
    case SVGA3D_TEX_FILTER_ANISOTROPIC:
        return D3D9_TEXF_ANISOTROPIC;
    case SVGA3D_TEX_FILTER_PYRAMIDALQUAD:
        return D3D9_TEXF_PYRAMIDALQUAD;
    case SVGA3D_TEX_FILTER_GAUSSIANQUAD:
        return D3D9_TEXF_GAUSSIANQUAD;
    default:
        return D3D9_TEXF_POINT;
    }
}

uint32_t vmsvga3d_d3d9_surface_format(SVGA3dSurfaceFormat format)
{
    if ((uint32_t)format >= SVGA3D_FORMAT_MAX) {
        return D3D9_FMT_UNKNOWN;
    }

    return vmsvga3d_d3d9_format_map[format];
}

static bool vmsvga3d_d3d9_depth_format(uint32_t format)
{
    return format == D3D9_FMT_D24S8 || format == D3D9_FMT_D24X8 ||
           format == D3D9_FMT_D32 || format == D3D9_FMT_D16;
}

SVGA3dSurface1Flags vmsvga3d_d3d9_normalize_surface_flags(
    SVGA3dSurface1Flags flags, SVGA3dSurfaceFormat format)
{
    switch (format) {
    case SVGA3D_Z_D32:
    case SVGA3D_Z_D16:
    case SVGA3D_Z_D24S8:
    case SVGA3D_Z_D15S1:
    case SVGA3D_Z_D24X8:
    case SVGA3D_Z_DF16:
    case SVGA3D_Z_DF24:
    case SVGA3D_Z_D24S8_INT:
        flags |= (SVGA3dSurface1Flags)SVGA3D_SURFACE_HINT_DEPTHSTENCIL;
        break;
    case SVGA3D_DXT1:
    case SVGA3D_DXT2:
    case SVGA3D_DXT3:
    case SVGA3D_DXT4:
    case SVGA3D_DXT5:
    case SVGA3D_BUMPU8V8:
    case SVGA3D_BUMPL6V5U5:
    case SVGA3D_BUMPX8L8V8U8:
    case SVGA3D_V8U8:
    case SVGA3D_Q8W8V8U8:
    case SVGA3D_CxV8U8:
    case SVGA3D_X8L8V8U8:
    case SVGA3D_A2W10V10U10:
    case SVGA3D_V16U16:
    case SVGA3D_X8R8G8B8:
    case SVGA3D_A8R8G8B8:
    case SVGA3D_R5G6B5:
    case SVGA3D_X1R5G5B5:
    case SVGA3D_A1R5G5B5:
    case SVGA3D_A4R4G4B4:
    case SVGA3D_UYVY:
    case SVGA3D_YUY2:
    case SVGA3D_NV12:
    case SVGA3D_YV12:
        flags |= (SVGA3dSurface1Flags)SVGA3D_SURFACE_HINT_TEXTURE;
        break;
    default:
        break;
    }

    return flags;
}

uint32_t vmsvga3d_d3d9_surface_usage(SVGA3dSurface1Flags flags)
{
    uint32_t usage = 0;

    if (flags & SVGA3D_SURFACE_HINT_DYNAMIC) {
        usage |= D3D9_USAGE_DYNAMIC;
    }

    if (flags & SVGA3D_SURFACE_HINT_RENDERTARGET) {
        usage |= D3D9_USAGE_RENDERTARGET;
    }

    if (flags & SVGA3D_SURFACE_HINT_DEPTHSTENCIL) {
        usage |= D3D9_USAGE_DEPTHSTENCIL;
    }

    if (flags & SVGA3D_SURFACE_HINT_WRITEONLY) {
        usage |= D3D9_USAGE_WRITEONLY;
    }

    if (flags & SVGA3D_SURFACE_AUTOGENMIPMAPS) {
        usage |= D3D9_USAGE_AUTOGENMIPMAP;
    }

    return usage;
}

uint32_t vmsvga3d_d3d9_actual_format(
    uint32_t requested_format, const VMSVGA3DD3D9ResourceCaps *caps)
{
    if (caps == NULL) {
        return requested_format;
    }

    /* The generic planar plan uses BGRA.  Runtime texture materialization
     * selects native YUV separately after checking the live adapter. */
    if (requested_format == VMSVGA3D_D3D9_MAKE_FOURCC('N', 'V', '1', '2') ||
        requested_format == VMSVGA3D_D3D9_MAKE_FOURCC('Y', 'V', '1', '2')) {
        return D3D9_FMT_A8R8G8B8;
    }

    if (requested_format == VMSVGA3D_D3D9_MAKE_FOURCC('U', 'Y', 'V', 'Y') &&
        !caps->supports_uyvy) {
        return D3D9_FMT_A8R8G8B8;
    }

    if (requested_format == VMSVGA3D_D3D9_MAKE_FOURCC('Y', 'U', 'Y', '2') &&
        !caps->supports_yuy2) {
        return D3D9_FMT_A8R8G8B8;
    }

    if (requested_format == D3D9_FMT_A8B8G8R8 &&
        !caps->supports_a8b8g8r8) {
        return D3D9_FMT_A8R8G8B8;
    }

    return requested_format;
}

static void vmsvga3d_d3d9_create_desc(
    VMSVGA3DD3D9CreateDesc *desc, uint32_t resource_type,
    const VMSVGA3DD3D9SurfaceInfo *surface, uint32_t levels,
    uint32_t usage, uint32_t format, uint32_t pool)
{
    memset(desc, 0, sizeof(*desc));

    desc->valid = true;
    desc->resource_type = resource_type;
    desc->width = surface->size.width;
    desc->height = surface->size.height;
    desc->depth = surface->size.depth;
    desc->levels = levels;
    desc->usage = usage;
    desc->format = format;
    desc->pool = pool;
}

static void vmsvga3d_d3d9_surface_desc(
    VMSVGA3DD3D9CreateDesc *desc, const VMSVGA3DD3D9SurfaceInfo *surface,
    uint32_t usage, uint32_t format, bool lockable)
{
    vmsvga3d_d3d9_create_desc(desc, D3D9_RTYPE_SURFACE, surface, 1, usage,
                              format, D3D9_POOL_DEFAULT);

    desc->depth = 1;
    desc->multisample_type =
        vmsvga3d_d3d9_multisample_type(surface->multisample_count);
    desc->multisample_quality =
        desc->multisample_type != 0 && surface->multisample_quality_levels > 0
            ? surface->multisample_quality_levels - 1
            : 0;
    desc->lockable = lockable;
}

static bool vmsvga3d_d3d9_texture_speculative_rt(SVGA3dSurfaceFormat format)
{
    switch (format) {
    case SVGA3D_DXT1:
    case SVGA3D_DXT2:
    case SVGA3D_DXT3:
    case SVGA3D_DXT4:
    case SVGA3D_DXT5:
    case SVGA3D_ATI1:
    case SVGA3D_ATI2:
    case SVGA3D_BUMPU8V8:
    case SVGA3D_BUMPL6V5U5:
    case SVGA3D_BUMPX8L8V8U8:
    case SVGA3D_V8U8:
    case SVGA3D_Q8W8V8U8:
    case SVGA3D_CxV8U8:
    case SVGA3D_X8L8V8U8:
    case SVGA3D_A2W10V10U10:
    case SVGA3D_V16U16:
    case SVGA3D_R8G8B8A8_SNORM:
    case SVGA3D_LUMINANCE8:
    case SVGA3D_LUMINANCE4_ALPHA4:
    case SVGA3D_LUMINANCE16:
    case SVGA3D_LUMINANCE8_ALPHA8:
    case SVGA3D_ALPHA8:
    case SVGA3D_UYVY:
    case SVGA3D_YUY2:
    case SVGA3D_NV12:
    case SVGA3D_YV12:
        return false;
    default:
        return true;
    }
}

static void vmsvga3d_d3d9_texture_plan(
    const VMSVGA3DD3D9SurfaceInfo *surface,
    VMSVGA3DD3D9ResourcePlan *plan)
{
    /*
     * Host 2D/cube/volume textures upload through a D3DPOOL_SYSTEMMEM bounce
     * resource via UpdateSurface/UpdateTexture.  Native Windows d3d9.dll
     * rejects UpdateSurface/UpdateTexture onto D3DUSAGE_DYNAMIC destinations,
     * rejects D3DUSAGE_DYNAMIC | D3DUSAGE_RENDERTARGET, rejects
     * D3DUSAGE_AUTOGENMIPMAP on SYSTEMMEM bounce textures, and rejects
     * D3DUSAGE_AUTOGENMIPMAP when Levels > 1.
     */
    uint32_t texture_usage =
        plan->base_usage & ~(D3D9_USAGE_DYNAMIC | D3D9_USAGE_WRITEONLY);
    uint32_t target_usage =
        plan->post_usage & ~(D3D9_USAGE_DYNAMIC | D3D9_USAGE_WRITEONLY);
    bool color_target = plan->use == VMSVGA3D_D3D9_RESOURCE_USE_COLOR_TARGET;

    if (surface->mip_levels > 1) {
        texture_usage &= ~D3D9_USAGE_AUTOGENMIPMAP;
        target_usage &= ~D3D9_USAGE_AUTOGENMIPMAP;
    }

    if (plan->normalized_surface_flags & SVGA3D_SURFACE_CUBEMAP) {
        uint32_t primary_usage =
            color_target ? (target_usage | D3D9_USAGE_RENDERTARGET)
                         : target_usage;
        uint32_t fallback_usage = color_target ? D3D9_USAGE_RENDERTARGET : 0u;

        vmsvga3d_d3d9_create_desc(&plan->primary, D3D9_RTYPE_CUBE_TEXTURE,
                                  surface, surface->mip_levels, primary_usage,
                                  plan->actual_format, D3D9_POOL_DEFAULT);
        plan->primary.height = plan->primary.width;
        plan->primary.depth = 1;
        plan->primary.shared_handle = true;
        plan->bounce = plan->primary;
        plan->bounce.usage = 0u;
        plan->bounce.pool = D3D9_POOL_SYSTEMMEM;
        plan->bounce.shared_handle = false;
        plan->has_bounce = true;
        if (fallback_usage != primary_usage) {
            plan->fallback = plan->primary;
            plan->fallback.usage = fallback_usage;
            plan->has_fallback = true;
        }
    } else if (vmsvga3d_d3d9_depth_format(plan->actual_format)) {
        vmsvga3d_d3d9_create_desc(&plan->primary, D3D9_RTYPE_TEXTURE, surface,
                                  1, D3D9_USAGE_DEPTHSTENCIL,
                                  VMSVGA3D_D3D9_MAKE_FOURCC('I', 'N', 'T', 'Z'),
                                  D3D9_POOL_DEFAULT);
        plan->primary.depth = 1;
        plan->primary.shared_handle = true;
        plan->stencil_as_texture = true;
    } else if ((plan->normalized_surface_flags & SVGA3D_SURFACE_VOLUME) != 0 ||
               surface->size.depth > 1) {
        uint32_t primary_usage = texture_usage & ~D3D9_USAGE_RENDERTARGET;
        uint32_t fallback_usage = 0u;

        vmsvga3d_d3d9_create_desc(&plan->primary, D3D9_RTYPE_VOLUME_TEXTURE,
                                  surface, surface->mip_levels, primary_usage,
                                  plan->actual_format, D3D9_POOL_DEFAULT);
        plan->primary.shared_handle = true;
        plan->bounce = plan->primary;
        plan->bounce.usage = 0u;
        plan->bounce.pool = D3D9_POOL_SYSTEMMEM;
        plan->bounce.shared_handle = false;
        plan->has_bounce = true;
        if (fallback_usage != primary_usage) {
            plan->fallback = plan->primary;
            plan->fallback.usage = fallback_usage;
            plan->has_fallback = true;
        }
    } else {
        uint32_t primary_usage;
        uint32_t fallback_usage;

        if (color_target) {
            primary_usage = target_usage | D3D9_USAGE_RENDERTARGET;
            fallback_usage = D3D9_USAGE_RENDERTARGET;
        } else {
            /* Ordinary 2D textures are created render-target capable when the
             * format supports it so a later target bind need not rematerialize
             * the resource.  Non-RT formats (DXT, bump/normal, luminance/alpha,
             * YUV) skip speculative RENDERTARGET to avoid guaranteed failures. */
            primary_usage = texture_usage;
            if (vmsvga3d_d3d9_texture_speculative_rt(surface->format) &&
                (texture_usage & D3D9_USAGE_AUTOGENMIPMAP) == 0) {
                primary_usage |= D3D9_USAGE_RENDERTARGET;
            }
            fallback_usage = 0u;
        }

        vmsvga3d_d3d9_create_desc(&plan->primary, D3D9_RTYPE_TEXTURE, surface,
                                  surface->mip_levels, primary_usage,
                                  plan->actual_format, D3D9_POOL_DEFAULT);
        plan->primary.depth = 1;
        plan->primary.shared_handle = true;
        plan->bounce = plan->primary;
        plan->bounce.usage = 0u;
        plan->bounce.pool = D3D9_POOL_SYSTEMMEM;
        plan->bounce.shared_handle = false;
        plan->has_bounce = true;
        if (fallback_usage != primary_usage) {
            plan->fallback = plan->primary;
            plan->fallback.usage = fallback_usage;
            plan->has_fallback = true;
        }
        if (plan->actual_format != plan->requested_format) {
            plan->emulated = plan->primary;
            plan->emulated.shared_handle = false;
            plan->has_emulated = true;
            plan->needs_format_conversion = true;
        }
    }

    if (surface->autogen_filter != SVGA3D_TEX_FILTER_NONE) {
        plan->set_autogen_filter = true;
        plan->autogen_filter =
            vmsvga3d_d3d9_sampler_filter(surface->autogen_filter);
    }
}

bool vmsvga3d_d3d9_resource_plan(
    const VMSVGA3DD3D9SurfaceInfo *surface, VMSVGA3DD3D9ResourceUse use,
    const VMSVGA3DD3D9ResourceCaps *caps, VMSVGA3DD3D9ResourcePlan *plan)
{
    if (surface == NULL || caps == NULL || plan == NULL) {
        return false;
    }

    memset(plan, 0, sizeof(*plan));

    plan->use = use;
    plan->normalized_surface_flags = vmsvga3d_d3d9_normalize_surface_flags(
        surface->surface_flags, surface->format);
    plan->requested_format = vmsvga3d_d3d9_surface_format(surface->format);
    plan->actual_format =
        vmsvga3d_d3d9_actual_format(plan->requested_format, caps);
    plan->base_usage =
        vmsvga3d_d3d9_surface_usage(plan->normalized_surface_flags);
    plan->post_surface_flags = plan->normalized_surface_flags;
    plan->post_usage = plan->base_usage;

    if (surface->multisample_count > 1 &&
        use != VMSVGA3D_D3D9_RESOURCE_USE_COLOR_TARGET &&
        use != VMSVGA3D_D3D9_RESOURCE_USE_DEPTH_TARGET) {
        return false;
    }

    if (use == VMSVGA3D_D3D9_RESOURCE_USE_VERTEX_BUFFER ||
        use == VMSVGA3D_D3D9_RESOURCE_USE_INDEX_BUFFER) {
        uint32_t type = use == VMSVGA3D_D3D9_RESOURCE_USE_VERTEX_BUFFER
                            ? D3D9_RTYPE_VERTEX_BUFFER
                            : D3D9_RTYPE_INDEX_BUFFER;
        vmsvga3d_d3d9_create_desc(&plan->primary, type, surface, 1,
                                  D3D9_USAGE_DYNAMIC | D3D9_USAGE_WRITEONLY,
                                  D3D9_FMT_UNKNOWN, D3D9_POOL_DEFAULT);
        plan->primary.length = surface->surface_bytes;
        plan->primary.width = 0;
        plan->primary.height = 0;
        plan->primary.depth = 0;
        if (use == VMSVGA3D_D3D9_RESOURCE_USE_INDEX_BUFFER) {
            plan->primary.format = surface->index_width == sizeof(uint16_t)
                                       ? D3D9_FMT_INDEX16
                                       : D3D9_FMT_INDEX32;
            plan->post_surface_flags |=
                (SVGA3dSurface1Flags)SVGA3D_SURFACE_HINT_INDEXBUFFER;
        } else {
            plan->post_surface_flags |=
                (SVGA3dSurface1Flags)SVGA3D_SURFACE_HINT_VERTEXBUFFER;
        }
        return true;
    }

    if (plan->requested_format == D3D9_FMT_UNKNOWN ||
        (surface->multisample_count > 1 &&
         vmsvga3d_d3d9_multisample_type(surface->multisample_count) == 0)) {
        return false;
    }

    if (use == VMSVGA3D_D3D9_RESOURCE_USE_TEXTURE) {
        vmsvga3d_d3d9_texture_plan(surface, plan);
        return true;
    }

    if (use == VMSVGA3D_D3D9_RESOURCE_USE_COLOR_TARGET) {
        plan->post_surface_flags |=
            (SVGA3dSurface1Flags)SVGA3D_SURFACE_HINT_RENDERTARGET;
        plan->post_usage |= D3D9_USAGE_RENDERTARGET;
        if (surface->multisample_count <= 1 &&
            (plan->normalized_surface_flags & SVGA3D_SURFACE_HINT_TEXTURE)) {
            vmsvga3d_d3d9_texture_plan(surface, plan);
            plan->use = use;
        } else {
            vmsvga3d_d3d9_surface_desc(&plan->primary, surface,
                                       D3D9_USAGE_RENDERTARGET,
                                       plan->actual_format,
                                       surface->multisample_count <= 1);
        }
        return true;
    }

    if (use == VMSVGA3D_D3D9_RESOURCE_USE_DEPTH_TARGET) {
        VMSVGA3DD3D9CreateDesc depth_surface;
        uint32_t ms = vmsvga3d_d3d9_multisample_type(surface->multisample_count);

        plan->post_surface_flags |=
            (SVGA3dSurface1Flags)SVGA3D_SURFACE_HINT_DEPTHSTENCIL;
        plan->post_usage |= D3D9_USAGE_DEPTHSTENCIL;
        vmsvga3d_d3d9_surface_desc(&depth_surface, surface,
                                   D3D9_USAGE_DEPTHSTENCIL,
                                   plan->actual_format, false);
        if (caps->supports_intz && ms == 0 &&
            (plan->normalized_surface_flags & SVGA3D_SURFACE_HINT_TEXTURE) &&
            vmsvga3d_d3d9_depth_format(plan->actual_format)) {
            vmsvga3d_d3d9_texture_plan(surface, plan);
            plan->use = use;
            plan->surface_fallback = depth_surface;
            plan->has_surface_fallback = true;
        } else {
            plan->primary = depth_surface;
        }
        return true;
    }

    return false;
}

uint32_t vmsvga3d_d3d9_multisample_type(uint32_t sample_count)
{
    return sample_count >= 2 && sample_count <= 16 ? sample_count : 0;
}

bool vmsvga3d_d3d9_transform_type(SVGA3dTransformType type,
                                   uint32_t *d3d_transform)
{
    if (d3d_transform == NULL) {
        return false;
    }

    switch (type) {
    case SVGA3D_TRANSFORM_VIEW:
        *d3d_transform = D3D9_TS_VIEW;
        return true;
    case SVGA3D_TRANSFORM_PROJECTION:
        *d3d_transform = D3D9_TS_PROJECTION;
        return true;
    case SVGA3D_TRANSFORM_WORLD:
    case SVGA3D_TRANSFORM_WORLD1:
    case SVGA3D_TRANSFORM_WORLD2:
    case SVGA3D_TRANSFORM_WORLD3:
        *d3d_transform = D3D9_TS_WORLD0 +
                         (type == SVGA3D_TRANSFORM_WORLD
                              ? 0
                              : type - SVGA3D_TRANSFORM_WORLD1 + 1);
        return true;
    case SVGA3D_TRANSFORM_TEXTURE0:
    case SVGA3D_TRANSFORM_TEXTURE1:
    case SVGA3D_TRANSFORM_TEXTURE2:
    case SVGA3D_TRANSFORM_TEXTURE3:
    case SVGA3D_TRANSFORM_TEXTURE4:
    case SVGA3D_TRANSFORM_TEXTURE5:
    case SVGA3D_TRANSFORM_TEXTURE6:
    case SVGA3D_TRANSFORM_TEXTURE7:
        *d3d_transform = D3D9_TS_TEXTURE0 + type - SVGA3D_TRANSFORM_TEXTURE0;
        return true;
    default:
        return false;
    }
}

void vmsvga3d_d3d9_apply_z_range(VMSVGA3DD3D9Viewport *viewport,
                                  const SVGA3dZRange *z_range)
{
    float min_z;
    float max_z;

    if (viewport == NULL || z_range == NULL) {
        return;
    }

    min_z = z_range->min;
    max_z = z_range->max;

    if (min_z < 0.0f) {
        min_z = 0.0f;
    }
    if (max_z > 1.0f) {
        max_z = 1.0f;
    }

    viewport->min_z = min_z;
    viewport->max_z = max_z;
}

VMSVGA3DD3D9TranslateResult
vmsvga3d_d3d9_render_state(const SVGA3dRenderState *state,
                            VMSVGA3DD3D9RenderStatePlan *plan)
{
    uint32_t d3d_state;

    if (state == NULL || plan == NULL || state->state >= SVGA3D_RS_MAX) {
        return VMSVGA3D_D3D9_TRANSLATE_INVALID;
    }

    memset(plan, 0, sizeof(*plan));

    if (state->state == SVGA3D_RS_INVALID ||
        vmsvga3d_d3d9_render_state_ignored(state->state)) {
        return VMSVGA3D_D3D9_TRANSLATE_IGNORE;
    }

    if (vmsvga3d_d3d9_direct_render_state(state->state, &d3d_state)) {
        plan->count = 1;
        plan->ops[0].state = d3d_state;
        plan->ops[0].value = state->uintValue;
        return VMSVGA3D_D3D9_TRANSLATE_EMIT;
    }

    plan->count = 1;

    switch (state->state) {
    case SVGA3D_RS_SRCBLEND:
        plan->ops[0].state = D3D9_RS_SRCBLEND;
        plan->ops[0].value = vmsvga3d_d3d9_blend(state->uintValue, D3D9_BLEND_ONE);
        break;
    case SVGA3D_RS_DSTBLEND:
        plan->ops[0].state = D3D9_RS_DESTBLEND;
        plan->ops[0].value = vmsvga3d_d3d9_blend(state->uintValue, D3D9_BLEND_ZERO);
        break;
    case SVGA3D_RS_SRCBLENDALPHA:
        plan->ops[0].state = D3D9_RS_SRCBLENDALPHA;
        plan->ops[0].value = vmsvga3d_d3d9_blend(state->uintValue, D3D9_BLEND_ONE);
        break;
    case SVGA3D_RS_DSTBLENDALPHA:
        plan->ops[0].state = D3D9_RS_DESTBLENDALPHA;
        plan->ops[0].value = vmsvga3d_d3d9_blend(state->uintValue, D3D9_BLEND_ZERO);
        break;
    case SVGA3D_RS_ALPHAREF:
        plan->ops[0].state = D3D9_RS_ALPHAREF;
        plan->ops[0].value = (uint8_t)(state->floatValue * 255.0f);
        break;
    case SVGA3D_RS_FILLMODE: {
          SVGA3dFillMode fill;
          fill.uintValue = state->uintValue;
          plan->ops[0].state = D3D9_RS_FILLMODE;
          switch (fill.mode) {
          case SVGA3D_FILLMODE_POINT:
              plan->ops[0].value = D3D9_FILL_POINT;
              break;
          case SVGA3D_FILLMODE_LINE:
              plan->ops[0].value = D3D9_FILL_WIREFRAME;
              break;
          case SVGA3D_FILLMODE_FILL:
              plan->ops[0].value = D3D9_FILL_SOLID;
              break;
          default:
              return VMSVGA3D_D3D9_TRANSLATE_INVALID;
          }
          break;
      }
    case SVGA3D_RS_CULLMODE:
        plan->ops[0].state = D3D9_RS_CULLMODE;
        switch (state->uintValue) {
        case SVGA3D_FACE_NONE:
            plan->ops[0].value = D3D9_CULL_NONE;
            break;
        case SVGA3D_FACE_FRONT:
        case SVGA3D_FACE_FRONT_BACK:
            plan->ops[0].value = D3D9_CULL_CW;
            break;
        case SVGA3D_FACE_BACK:
            plan->ops[0].value = D3D9_CULL_CCW;
            break;
        default:
            return VMSVGA3D_D3D9_TRANSLATE_INVALID;
        }
        break;
    case SVGA3D_RS_FOGMODE: {
          SVGA3dFogMode fog;
          uint32_t fog_value;
          uint32_t vertex_value = D3D9_FOG_NONE;
          uint32_t table_value = D3D9_FOG_NONE;

          fog.uintValue = state->uintValue;
          switch (fog.function) {
          case SVGA3D_FOGFUNC_INVALID:
              fog_value = D3D9_FOG_NONE;
              break;
          case SVGA3D_FOGFUNC_EXP:
              fog_value = D3D9_FOG_EXP;
              break;
          case SVGA3D_FOGFUNC_EXP2:
              fog_value = D3D9_FOG_EXP2;
              break;
          case SVGA3D_FOGFUNC_LINEAR:
              fog_value = D3D9_FOG_LINEAR;
              break;
          case SVGA3D_FOGFUNC_PER_VERTEX:
              if (fog.type != SVGA3D_FOGTYPE_VERTEX) {
                  return VMSVGA3D_D3D9_TRANSLATE_INVALID;
              }
              fog_value = D3D9_FOG_NONE;
              break;
          default:
              return VMSVGA3D_D3D9_TRANSLATE_INVALID;
          }
          if (fog.type == SVGA3D_FOGTYPE_VERTEX) {
              vertex_value = fog_value;
          } else if (fog.type == SVGA3D_FOGTYPE_PIXEL) {
              table_value = fog_value;
          } else if (fog.type == SVGA3D_FOGTYPE_INVALID &&
                     fog.function == SVGA3D_FOGFUNC_INVALID) {
              /* Zero-initialized fog mode disables both vertex and table fog. */
          } else {
              return VMSVGA3D_D3D9_TRANSLATE_INVALID;
          }

          plan->count = 0;
          if (fog.base == SVGA3D_FOGBASE_DEPTHBASED ||
              fog.base == SVGA3D_FOGBASE_RANGEBASED) {
              plan->ops[plan->count].state = D3D9_RS_RANGEFOGENABLE;
              plan->ops[plan->count].value =
                  fog.base == SVGA3D_FOGBASE_RANGEBASED ? 1u : 0u;
              plan->count++;
          }
          plan->ops[plan->count].state = D3D9_RS_FOGVERTEXMODE;
          plan->ops[plan->count].value = vertex_value;
          plan->count++;
          plan->ops[plan->count].state = D3D9_RS_FOGTABLEMODE;
          plan->ops[plan->count].value = table_value;
          plan->count++;
          break;
      }
    default:
        return VMSVGA3D_D3D9_TRANSLATE_INVALID;
    }

    return VMSVGA3D_D3D9_TRANSLATE_EMIT;
}

VMSVGA3DD3D9TranslateResult
vmsvga3d_d3d9_render_target(SVGA3dRenderTargetType type,
                             const SVGA3dSurfaceImageId *target,
                             VMSVGA3DD3D9RenderTargetPlan *plan)
{
    if (target == NULL || plan == NULL || (uint32_t)type >= SVGA3D_RT_MAX) {
        return VMSVGA3D_D3D9_TRANSLATE_INVALID;
    }

    memset(plan, 0, sizeof(*plan));
    plan->unbind = target->sid == SVGA3D_INVALID_ID;

    if (type == SVGA3D_RT_DEPTH) {
        plan->action = VMSVGA3D_D3D9_RT_ACTION_DEPTH_STENCIL;
        return VMSVGA3D_D3D9_TRANSLATE_EMIT;
    }

    if (type == SVGA3D_RT_STENCIL) {
        if (plan->unbind) {
            return VMSVGA3D_D3D9_TRANSLATE_IGNORE;
        }
        plan->action = VMSVGA3D_D3D9_RT_ACTION_DEPTH_STENCIL;
        return VMSVGA3D_D3D9_TRANSLATE_EMIT;
    }

    if (type >= SVGA3D_RT_COLOR0 && type <= SVGA3D_RT_COLOR7) {
        plan->action = VMSVGA3D_D3D9_RT_ACTION_COLOR;
        plan->color_index = type - SVGA3D_RT_COLOR0;
        plan->restore_viewport_zrange_scissor = !plan->unbind;
        return VMSVGA3D_D3D9_TRANSLATE_EMIT;
    }

    return VMSVGA3D_D3D9_TRANSLATE_INVALID;
}

uint32_t vmsvga3d_d3d9_sampler_index(uint32_t stage)
{
    if (stage < VMSVGA3D_D3D9_MAX_PIXEL_SAMPLERS) {
        return stage;
    }

    return VMSVGA3D_D3D9_DMAP_SAMPLER +
           stage - VMSVGA3D_D3D9_MAX_PIXEL_SAMPLERS;
}

VMSVGA3DD3D9TranslateResult
vmsvga3d_d3d9_texture_state(const SVGA3dTextureState *state,
                             VMSVGA3DD3D9TextureStatePlan *plan)
{
    uint32_t value;

    if (state == NULL || plan == NULL || state->name < SVGA3D_TS_MIN ||
        state->name >= SVGA3D_TS_MAX) {
        return VMSVGA3D_D3D9_TRANSLATE_INVALID;
    }

    memset(plan, 0, sizeof(*plan));

    if (state->name == SVGA3D_TS_BIND_TEXTURE) {
        if (state->stage >= VMSVGA3D_D3D9_MAX_SAMPLERS) {
            return VMSVGA3D_D3D9_TRANSLATE_IGNORE;
        }
        plan->action = VMSVGA3D_D3D9_TEXTURE_ACTION_BIND;
        plan->stage = vmsvga3d_d3d9_sampler_index(state->stage);
        plan->value = state->value;
        return VMSVGA3D_D3D9_TRANSLATE_EMIT;
    }

    switch (state->name) {
    case SVGA3D_TS_COLOROP:
        plan->state = D3D9_TSS_COLOROP;
        value = vmsvga3d_d3d9_texture_combiner(state->value);
        break;
    case SVGA3D_TS_COLORARG0:
        plan->state = D3D9_TSS_COLORARG0;
        value = vmsvga3d_d3d9_texture_arg(state->value);
        break;
    case SVGA3D_TS_COLORARG1:
        plan->state = D3D9_TSS_COLORARG1;
        value = vmsvga3d_d3d9_texture_arg(state->value);
        break;
    case SVGA3D_TS_COLORARG2:
        plan->state = D3D9_TSS_COLORARG2;
        value = vmsvga3d_d3d9_texture_arg(state->value);
        break;
    case SVGA3D_TS_ALPHAOP:
        plan->state = D3D9_TSS_ALPHAOP;
        value = vmsvga3d_d3d9_texture_combiner(state->value);
        break;
    case SVGA3D_TS_ALPHAARG0:
        plan->state = D3D9_TSS_ALPHAARG0;
        value = vmsvga3d_d3d9_texture_arg(state->value);
        break;
    case SVGA3D_TS_ALPHAARG1:
        plan->state = D3D9_TSS_ALPHAARG1;
        value = vmsvga3d_d3d9_texture_arg(state->value);
        break;
    case SVGA3D_TS_ALPHAARG2:
        plan->state = D3D9_TSS_ALPHAARG2;
        value = vmsvga3d_d3d9_texture_arg(state->value);
        break;
    case SVGA3D_TS_BUMPENVMAT00:
        plan->state = D3D9_TSS_BUMPENVMAT00;
        value = state->value;
        break;
    case SVGA3D_TS_BUMPENVMAT01:
        plan->state = D3D9_TSS_BUMPENVMAT01;
        value = state->value;
        break;
    case SVGA3D_TS_BUMPENVMAT10:
        plan->state = D3D9_TSS_BUMPENVMAT10;
        value = state->value;
        break;
    case SVGA3D_TS_BUMPENVMAT11:
        plan->state = D3D9_TSS_BUMPENVMAT11;
        value = state->value;
        break;
    case SVGA3D_TS_TEXCOORDINDEX:
        plan->state = D3D9_TSS_TEXCOORDINDEX;
        value = state->value;
        break;
    case SVGA3D_TS_BUMPENVLSCALE:
        plan->state = D3D9_TSS_BUMPENVLSCALE;
        value = state->value;
        break;
    case SVGA3D_TS_BUMPENVLOFFSET:
        plan->state = D3D9_TSS_BUMPENVLOFFSET;
        value = state->value;
        break;
    case SVGA3D_TS_TEXTURETRANSFORMFLAGS:
        plan->state = D3D9_TSS_TEXTURETRANSFORMFLAGS;
        value = vmsvga3d_d3d9_texture_transform(state->value);
        break;
    case SVGA3D_TS_CONSTANT:
        plan->state = D3D9_TSS_CONSTANT;
        value = state->value;
        break;
    case SVGA3D_TS_TEXCOORDGEN:
    case SVGA3D_TS_COLOR_KEY_ENABLE:
    case SVGA3D_TS_COLOR_KEY:
        return VMSVGA3D_D3D9_TRANSLATE_IGNORE;
    default:
        goto sampler_state;
    }

    if (state->stage >= VMSVGA3D_D3D9_MAX_TEXTURE_STAGES) {
        return VMSVGA3D_D3D9_TRANSLATE_IGNORE;
    }

    plan->action = VMSVGA3D_D3D9_TEXTURE_ACTION_STAGE_STATE;
    plan->stage = state->stage;
    plan->value = value;

    return VMSVGA3D_D3D9_TRANSLATE_EMIT;

sampler_state:

    if (state->stage >= VMSVGA3D_D3D9_MAX_SAMPLERS) {
        return VMSVGA3D_D3D9_TRANSLATE_IGNORE;
    }

    plan->action = VMSVGA3D_D3D9_TEXTURE_ACTION_SAMPLER_STATE;
    plan->stage = vmsvga3d_d3d9_sampler_index(state->stage);
    plan->value = state->value;

    switch (state->name) {
    case SVGA3D_TS_ADDRESSU:
        plan->state = D3D9_SAMP_ADDRESSU;
        plan->value = vmsvga3d_d3d9_texture_address(state->value);
        break;
    case SVGA3D_TS_ADDRESSV:
        plan->state = D3D9_SAMP_ADDRESSV;
        plan->value = vmsvga3d_d3d9_texture_address(state->value);
        break;
    case SVGA3D_TS_ADDRESSW:
        plan->state = D3D9_SAMP_ADDRESSW;
        plan->value = vmsvga3d_d3d9_texture_address(state->value);
        break;
    case SVGA3D_TS_MIPFILTER:
        plan->state = D3D9_SAMP_MIPFILTER;
        plan->value = vmsvga3d_d3d9_sampler_filter(state->value);
        break;
    case SVGA3D_TS_MAGFILTER:
        plan->state = D3D9_SAMP_MAGFILTER;
        plan->value = vmsvga3d_d3d9_sampler_filter(state->value);
        break;
    case SVGA3D_TS_MINFILTER:
        plan->state = D3D9_SAMP_MINFILTER;
        plan->value = vmsvga3d_d3d9_sampler_filter(state->value);
        break;
    case SVGA3D_TS_BORDERCOLOR:
        plan->state = D3D9_SAMP_BORDERCOLOR;
        break;
    case SVGA3D_TS_TEXTURE_LOD_BIAS:
        plan->state = D3D9_SAMP_MIPMAPLODBIAS;
        break;
    case SVGA3D_TS_TEXTURE_MIPMAP_LEVEL:
        plan->state = D3D9_SAMP_MAXMIPLEVEL;
        break;
    case SVGA3D_TS_TEXTURE_ANISOTROPIC_LEVEL:
        plan->state = D3D9_SAMP_MAXANISOTROPY;
        break;
    case SVGA3D_TS_GAMMA:
        plan->state = D3D9_SAMP_SRGBTEXTURE;
        plan->value =
            (state->value != 0u && state->floatValue != 1.0f) ? 1u : 0u;
        break;
    default:
        memset(plan, 0, sizeof(*plan));
        return VMSVGA3D_D3D9_TRANSLATE_IGNORE;
    }

    return VMSVGA3D_D3D9_TRANSLATE_EMIT;
}

static void vmsvga3d_d3d9_color(const float input[4],
                                 VMSVGA3DD3D9Color *output)
{
    output->r = input[0];
    output->g = input[1];
    output->b = input[2];
    output->a = input[3];
}

bool vmsvga3d_d3d9_material(SVGA3dFace face,
                             const SVGA3dMaterial *material,
                             VMSVGA3DD3D9Material *d3d_material)
{
    if ((uint32_t)face >= SVGA3D_FACE_MAX || material == NULL ||
        d3d_material == NULL) {
        return false;
    }

    vmsvga3d_d3d9_color(material->diffuse, &d3d_material->diffuse);
    vmsvga3d_d3d9_color(material->ambient, &d3d_material->ambient);
    vmsvga3d_d3d9_color(material->specular, &d3d_material->specular);
    vmsvga3d_d3d9_color(material->emissive, &d3d_material->emissive);
    d3d_material->power = material->shininess;

    return true;
}

static void vmsvga3d_d3d9_sanitize_spot_light(VMSVGA3DD3D9Light *d3d_light)
{
    /*
     * Some Windows D3D9 fixed-function vertex lighting drivers/translators
     * evaluate spotlight cone falloff as:
     *
     *   spot = pow(max(0, (rho - cos(phi/2)) / (cos(theta/2) - cos(phi/2))),
     *              falloff)
     *
     * without clamping the ratio to 1.0 when rho > cos(theta/2).  Hard-edged
     * spotlights with theta == phi (such as The Sims 2 Create-A-Sim rim/prop
     * lights) divide by zero and blow out to +Inf/NaN, and clamping only
     * theta = 0.0 while leaving narrow phi / non-unit falloff intact changes
     * attenuation on games such as IGI 2.
     *
     * Normalizing direction (so rho = dot(-L, D) <= 1.0) and normalizing the
     * spotlight cone to a bounded linear hemisphere (theta = 0.0, phi = pi,
     * falloff = 1.0, giving cos(theta/2) = 1.0, cos(phi/2) = 0.0, and
     * spot = max(0, rho) in [0.0, 1.0]) eliminates both cone division and
     * pow() blow-out without regressing spotlight lighting across tested
     * titles.
     */
    const float pi = 3.14159265358979323846f;
    float dx = d3d_light->direction.x;
    float dy = d3d_light->direction.y;
    float dz = d3d_light->direction.z;
    float len_sq;

    if (!isfinite(dx) || !isfinite(dy) || !isfinite(dz)) {
        dx = 0.0f;
        dy = 0.0f;
        dz = 1.0f;
    }
    len_sq = dx * dx + dy * dy + dz * dz;
    if (isfinite(len_sq) && len_sq > 0.0f) {
        float inv_len = 1.0f / sqrtf(len_sq);
        d3d_light->direction.x = dx * inv_len;
        d3d_light->direction.y = dy * inv_len;
        d3d_light->direction.z = dz * inv_len;
    } else {
        d3d_light->direction.x = 0.0f;
        d3d_light->direction.y = 0.0f;
        d3d_light->direction.z = 1.0f;
    }

    d3d_light->theta = 0.0f;
    d3d_light->phi = pi;
    d3d_light->falloff = 1.0f;
}

bool vmsvga3d_d3d9_light(const SVGA3dLightData *light,
                          VMSVGA3DD3D9Light *d3d_light)
{
    if (light == NULL || d3d_light == NULL) {
        return false;
    }

    switch (light->type) {
    case SVGA3D_LIGHTTYPE_POINT:
        d3d_light->type = D3D9_LIGHT_POINT;
        break;
    case SVGA3D_LIGHTTYPE_SPOT1:
    case SVGA3D_LIGHTTYPE_SPOT2:
        d3d_light->type = D3D9_LIGHT_SPOT;
        break;
    case SVGA3D_LIGHTTYPE_DIRECTIONAL:
        d3d_light->type = D3D9_LIGHT_DIRECTIONAL;
        break;
    default:
        return false;
    }

    vmsvga3d_d3d9_color(light->diffuse, &d3d_light->diffuse);
    vmsvga3d_d3d9_color(light->specular, &d3d_light->specular);
    vmsvga3d_d3d9_color(light->ambient, &d3d_light->ambient);

    d3d_light->position.x = light->position[0];
    d3d_light->position.y = light->position[1];
    d3d_light->position.z = light->position[2];
    d3d_light->direction.x = light->direction[0];
    d3d_light->direction.y = light->direction[1];
    d3d_light->direction.z = light->direction[2];
    d3d_light->range = light->range;
    d3d_light->falloff = light->falloff;
    d3d_light->attenuation0 = light->attenuation0;
    d3d_light->attenuation1 = light->attenuation1;
    d3d_light->attenuation2 = light->attenuation2;
    d3d_light->theta = light->theta;
    d3d_light->phi = light->phi;

    if (d3d_light->type == D3D9_LIGHT_SPOT) {
        vmsvga3d_d3d9_sanitize_spot_light(d3d_light);
    }

    return true;
}

void vmsvga3d_d3d9_apply_viewport(VMSVGA3DD3D9Viewport *viewport,
                                   const SVGA3dRect *rect)
{
    if (viewport == NULL || rect == NULL) {
        return;
    }

    viewport->x = rect->x;
    viewport->y = rect->y;
    viewport->width = rect->w;
    viewport->height = rect->h;
}

void vmsvga3d_d3d9_rect(const SVGA3dRect *rect,
                         VMSVGA3DD3D9Rect *d3d_rect)
{
    uint32_t right;
    uint32_t bottom;

    if (rect == NULL || d3d_rect == NULL) {
        return;
    }

    right = rect->x + rect->w;
    bottom = rect->y + rect->h;

    d3d_rect->left = (int32_t)rect->x;
    d3d_rect->top = (int32_t)rect->y;
    d3d_rect->right = (int32_t)right;
    d3d_rect->bottom = (int32_t)bottom;
}

uint32_t vmsvga3d_d3d9_clear_flags(SVGA3dClearFlag flags)
{
    uint32_t d3d_flags = 0;

    if (flags & SVGA3D_CLEAR_COLOR) {
        d3d_flags |= D3D9_CLEAR_TARGET;
    }

    if (flags & SVGA3D_CLEAR_DEPTH) {
        d3d_flags |= D3D9_CLEAR_ZBUFFER;
    }

    if (flags & SVGA3D_CLEAR_STENCIL) {
        d3d_flags |= D3D9_CLEAR_STENCIL;
    }

    return d3d_flags;
}

bool vmsvga3d_d3d9_clear_plan(
    SVGA3dClearFlag flags, uint32_t color, float depth, uint32_t stencil,
    uint32_t rect_count, uint32_t target_width, uint32_t target_height,
    uint32_t active_render_target_mask, VMSVGA3DD3D9ClearPlan *plan)
{
    if (plan == NULL || target_width == 0 || target_height == 0 ||
        target_width > INT32_MAX || target_height > INT32_MAX) {
        return false;
    }

    memset(plan, 0, sizeof(*plan));

    plan->execution = VMSVGA3D_D3D9_EXECUTION_GPU_PREFERRED;
    plan->cpu_fallback_allowed = true;
    plan->require_color0 = true;
    plan->flags = vmsvga3d_d3d9_clear_flags(flags);
    plan->color = color;
    plan->depth = depth;
    plan->stencil = stencil;
    plan->rect_count = rect_count;
    plan->convert_rectangles = rect_count != 0;
    plan->save_scissor = true;
    plan->override_scissor = true;
    plan->clear_scissor.left = 0;
    plan->clear_scissor.top = 0;
    plan->clear_scissor.right = (int32_t)target_width;
    plan->clear_scissor.bottom = (int32_t)target_height;
    plan->restore_scissor = true;
    plan->clear = true;
    plan->track_active_render_targets = true;
    plan->active_render_target_mask = active_render_target_mask;

    return true;
}

bool vmsvga3d_d3d9_vertex_element(const SVGA3dVertexArrayIdentity *identity,
                                   uint32_t stream, uint32_t offset,
                                   VMSVGA3DD3D9VertexElement *element)
{
    if (identity == NULL || element == NULL) {
        return false;
    }

    /* D3DVERTEXELEMENT9 stores these fields as WORD/BYTE.  Preserve the ABI's
     * direct narrowing behavior when converting the wider SVGA fields. */
    element->stream = (uint16_t)stream;
    element->offset = (uint16_t)offset;
    element->type = (uint8_t)identity->type;
    element->method = (uint8_t)identity->method;
    element->usage = (uint8_t)identity->usage;
    element->usage_index = (uint8_t)identity->usageIndex;

    return true;
}

static uint32_t vmsvga3d_d3d9_decl_type_size(uint8_t decl_type)
{
    switch (decl_type) {
    case 0:  /* D3DDECLTYPE_FLOAT1 */
    case 4:  /* D3DDECLTYPE_D3DCOLOR */
    case 5:  /* D3DDECLTYPE_UBYTE4 */
    case 6:  /* D3DDECLTYPE_SHORT2 */
    case 8:  /* D3DDECLTYPE_UBYTE4N */
    case 9:  /* D3DDECLTYPE_SHORT2N */
    case 11: /* D3DDECLTYPE_USHORT2N */
    case 13: /* D3DDECLTYPE_UDEC3 */
    case 14: /* D3DDECLTYPE_DEC3N */
    case 15: /* D3DDECLTYPE_FLOAT16_2 */
        return 4u;
    case 1:  /* D3DDECLTYPE_FLOAT2 */
    case 7:  /* D3DDECLTYPE_SHORT4 */
    case 10: /* D3DDECLTYPE_SHORT4N */
    case 12: /* D3DDECLTYPE_USHORT4N */
    case 16: /* D3DDECLTYPE_FLOAT16_4 */
        return 8u;
    case 2:  /* D3DDECLTYPE_FLOAT3 */
        return 12u;
    case 3:  /* D3DDECLTYPE_FLOAT4 */
        return 16u;
    default:
        return 0u;
    }
}

/*
 * VMware's Windows XP guest display driver (vmx_fb.dll) computes SVGA3D
 * vertex element offsets when translating D3D8 D3DVSD_REG declarations using
 * a 1-byte size for D3DVSDT_UBYTE4 (5) instead of 4 bytes.  Subsequent
 * elements in the same stream therefore arrive shifted by -3 bytes per UBYTE4
 * element (e.g. off=24 [UBYTE4], off=25 [FLOAT3], off=37 [FLOAT2] in a
 * 48-byte stride instead of 24, 28, 40).  Native Windows d3d9.dll
 * CreateVertexDeclaration() strictly requires DWORD-aligned element offsets
 * ((Offset & 3) == 0) and fails with E_FAIL, and any backend that accepted
 * those offsets would read misaligned attributes overlapping the UBYTE4 field.
 *
 * Detect and repair that exact 1-byte UBYTE4 stride bug per stream only when:
 *   1. The stream contains at least one unaligned element offset,
 *   2. Every (+3) shift is directly preceded by an offset group containing
 *      SVGA3D_DECLTYPE_UBYTE4 with raw delta == 1 (mod 4) (covering both
 *      adjacent fields and D3DVSD_SKIP(n) DWORD skips after UBYTE4), and
 *   3. Every repaired element offset is DWORD-aligned, non-overlapping with
 *      earlier offset groups, and fits within the stream stride.
 * Otherwise leave the stream untouched.
 */
static void vmsvga3d_d3d9_repair_ubyte4_stream_offsets(
    VMSVGA3DD3D9VertexElement *elements, uint32_t count, uint32_t stride)
{
    uint32_t order[SVGA3D_MAX_VERTEX_ARRAYS];
    uint32_t repaired[SVGA3D_MAX_VERTEX_ARRAYS];
    bool has_unaligned = false;
    uint32_t i;
    uint32_t shift = 0;
    uint32_t prev_raw = 0;
    uint32_t prev_group_end = 0;
    bool prev_group_has_ubyte4 = false;

    if (elements == NULL || count < 2u || count > SVGA3D_MAX_VERTEX_ARRAYS) {
        return;
    }

    for (i = 0; i < count; i++) {
        if ((elements[i].offset & 3u) != 0u) {
            has_unaligned = true;
            break;
        }
    }
    if (!has_unaligned) {
        return;
    }

    for (i = 0; i < count; i++) {
        uint32_t j = i;
        while (j > 0u &&
               elements[order[j - 1u]].offset > elements[i].offset) {
            order[j] = order[j - 1u];
            j--;
        }
        order[j] = i;
    }

    for (i = 0; i < count; i++) {
        const VMSVGA3DD3D9VertexElement *el = &elements[order[i]];
        uint32_t raw = el->offset;
        uint32_t elem_size = vmsvga3d_d3d9_decl_type_size(el->type);
        uint32_t adj;

        if (elem_size == 0u) {
            return;
        }

        if (i == 0u) {
            adj = raw;
            if ((adj & 3u) != 0u ||
                (stride != 0u && adj + elem_size > stride)) {
                return;
            }
            prev_raw = raw;
            prev_group_end = adj + elem_size;
            prev_group_has_ubyte4 = (el->type == SVGA3D_DECLTYPE_UBYTE4);
        } else if (raw == prev_raw) {
            adj = raw + shift;
            if (adj > UINT16_MAX || (adj & 3u) != 0u ||
                (stride != 0u && adj + elem_size > stride)) {
                return;
            }
            if (adj + elem_size > prev_group_end) {
                prev_group_end = adj + elem_size;
            }
            if (el->type == SVGA3D_DECLTYPE_UBYTE4) {
                prev_group_has_ubyte4 = true;
            }
        } else {
            if (prev_group_has_ubyte4 && ((raw - prev_raw) & 3u) == 1u) {
                shift += 3u;
            }
            adj = raw + shift;
            if (adj > UINT16_MAX || (adj & 3u) != 0u ||
                adj < prev_group_end ||
                (stride != 0u && adj + elem_size > stride)) {
                return;
            }
            prev_raw = raw;
            prev_group_end = adj + elem_size;
            prev_group_has_ubyte4 = (el->type == SVGA3D_DECLTYPE_UBYTE4);
        }

        repaired[i] = adj;
    }

    if (shift == 0u) {
        return;
    }

    for (i = 0; i < count; i++) {
        elements[order[i]].offset = (uint16_t)repaired[i];
    }
}

bool vmsvga3d_d3d9_vertex_layout(
    const SVGA3dVertexDecl *decls, uint32_t decl_count,
    const SVGA3dVertexDivisor *divisors, uint32_t divisor_count,
    VMSVGA3DD3D9VertexElement *elements, uint32_t element_capacity,
    VMSVGA3DD3D9VertexStream *streams, uint32_t stream_capacity,
    uint32_t *stream_count)
{
    uint32_t current = 0;
    uint32_t stream_id = 0;

    if (decls == NULL || elements == NULL || streams == NULL ||
        stream_count == NULL || decl_count == 0 || element_capacity < decl_count + 1 ||
        (divisor_count != 0 && (divisors == NULL || divisor_count != decl_count))) {
        return false;
    }

    while (current < decl_count) {
        uint32_t sid = decls[current].array.surfaceId;
        uint32_t stride = decls[current].array.stride;
        uint32_t min_offset = UINT32_MAX;
        uint32_t max_offset = 0;
        uint32_t end;

        if (stream_id >= stream_capacity) {
            return false;
        }

        for (end = current; end < decl_count; end++) {
            uint32_t offset;
            uint32_t new_min;
            uint32_t new_max;

            if (decls[end].array.surfaceId != sid ||
                decls[end].array.stride != stride ||
                (divisor_count != 0 &&
                 divisors[end].value != divisors[current].value)) {
                break;
            }
            offset = decls[end].array.offset;
            new_min = min_offset < offset ? min_offset : offset;
            new_max = max_offset > offset ? max_offset : offset;
            if (stride != 0 && new_max - new_min >= stride) {
                break;
            }
            min_offset = new_min;
            max_offset = new_max;
        }

        if (end == current) {
            return false;
        }

        streams[stream_id].surface_id = sid;
        streams[stream_id].source_offset = min_offset;
        streams[stream_id].stride = stride;
        streams[stream_id].frequency =
            divisor_count && divisors[current].value != 0 ?
            divisors[current].value : 1u;
        streams[stream_id].first_decl = current;
        streams[stream_id].decl_count = end - current;

        for (uint32_t i = current; i < end; i++) {
            if (!vmsvga3d_d3d9_vertex_element(&decls[i].identity, stream_id,
                                               decls[i].array.offset - min_offset,
                                               &elements[i])) {
                return false;
            }
        }
        vmsvga3d_d3d9_repair_ubyte4_stream_offsets(&elements[current],
                                                   end - current, stride);

        current = end;
        stream_id++;
    }

    /* D3DDECL_END(): { 0xff, 0, D3DDECLTYPE_UNUSED(17), 0, 0, 0 }. */
    elements[decl_count].stream = VMSVGA3D_D3D9_DECL_END_STREAM;
    elements[decl_count].offset = 0;
    elements[decl_count].type = 17;
    elements[decl_count].method = 0;
    elements[decl_count].usage = 0;
    elements[decl_count].usage_index = 0;
    *stream_count = stream_id;

    return true;
}

uint32_t vmsvga3d_d3d9_index_format(uint32_t index_width)
{
    return index_width == sizeof(uint16_t) ? 101u : 102u;
}

bool vmsvga3d_d3d9_indexed_draw(const SVGA3dVertexDecl *first_decl,
                                 const SVGA3dPrimitiveRange *range,
                                 uint32_t vertex_buffer_bytes,
                                 VMSVGA3DD3D9IndexedDraw *draw)
{
    uint32_t stride;

    if (first_decl == NULL || range == NULL || draw == NULL ||
        range->indexWidth == 0) {
        return false;
    }

    stride = first_decl->array.stride;

    if (first_decl->rangeHint.last > first_decl->rangeHint.first) {
        draw->num_vertices =
            first_decl->rangeHint.last - first_decl->rangeHint.first;
    } else {
        uint32_t total_vertices;
        int64_t avail;

        if (stride == 0) {
            return false;
        }
        total_vertices = vertex_buffer_bytes / stride;
        if (total_vertices == 0) {
            return false;
        }
        avail = (int64_t)total_vertices -
                (int64_t)(first_decl->array.offset / stride) -
                (int64_t)first_decl->rangeHint.first -
                (int64_t)range->indexBias;
        if (avail > 0 && avail <= UINT32_MAX) {
            draw->num_vertices = (uint32_t)avail;
        } else {
            draw->num_vertices = total_vertices;
        }
    }

    draw->base_vertex_index = (int32_t)range->indexBias;
    draw->min_vertex_index = 0;
    draw->start_index = range->indexArray.offset / range->indexWidth;
    draw->primitive_count = range->primitiveCount;

    return true;
}

bool vmsvga3d_d3d9_draw_range_plan(
    const SVGA3dVertexDecl *first_decl, const SVGA3dPrimitiveRange *range,
    uint32_t vertex_buffer_bytes, VMSVGA3DD3D9DrawRangePlan *plan)
{
    uint32_t primitive_type;

    if (first_decl == NULL || range == NULL || plan == NULL ||
        !vmsvga3d_d3d9_primitive_type(range->primType, range->primitiveCount,
                                      &primitive_type)) {
        return false;
    }

    memset(plan, 0, sizeof(*plan));

    plan->primitive_type = primitive_type;
    plan->primitive_count = range->primitiveCount;
    plan->index_surface_id = range->indexArray.surfaceId;

    if (range->indexArray.surfaceId == SVGA3D_INVALID_ID) {
        plan->action = VMSVGA3D_D3D9_DRAW_ACTION_NONINDEXED;
        plan->unbind_indices = true;
        /* VBox passes signed indexBias to D3D9's UINT StartVertex unchanged. */
        plan->start_vertex = (uint32_t)range->indexBias;
        return true;
    }

    if ((range->indexWidth != sizeof(uint16_t) &&
         range->indexWidth != sizeof(uint32_t)) ||
        !vmsvga3d_d3d9_indexed_draw(first_decl, range, vertex_buffer_bytes,
                                    &plan->indexed)) {
        return false;
    }

    plan->action = VMSVGA3D_D3D9_DRAW_ACTION_INDEXED;
    plan->sync_index_buffer = true;
    plan->index_format = vmsvga3d_d3d9_index_format(range->indexWidth);

    return true;
}

bool vmsvga3d_d3d9_draw_batch_plan(uint32_t stream_count,
                                    uint32_t vertex_decl_count,
                                    uint32_t divisor_count,
                                    VMSVGA3DD3D9DrawBatchPlan *plan)
{
    if (plan == NULL || stream_count == 0 ||
        stream_count > SVGA3D_MAX_VERTEX_ARRAYS || vertex_decl_count == 0 ||
        vertex_decl_count > SVGA3D_MAX_VERTEX_ARRAYS ||
        stream_count > vertex_decl_count ||
        (divisor_count != 0 && divisor_count != vertex_decl_count)) {
        return false;
    }

    memset(plan, 0, sizeof(*plan));

    plan->sync_vertex_buffers = true;
    plan->create_or_reuse_vertex_declaration = true;
    plan->begin_scene = true;
    plan->end_scene = true;
    plan->end_scene_after_draw_failure = true;
    plan->stream_count = stream_count;
    plan->reset_stream_sources = true;
    plan->reset_streams_after_draw_failure = true;
    plan->reset_stream_frequencies = divisor_count != 0;
    plan->clear_vertex_dirty_on_success = true;
    plan->clear_index_dirty_on_success = true;
    plan->track_context_usage_on_success = true;

    return true;
}

uint32_t vmsvga3d_d3d9_texture_filter(SVGA3dTextureFilter filter)
{
    return (uint32_t)filter;
}

bool vmsvga3d_d3d9_mipmap_plan(SVGA3dTextureFilter filter,
                                 VMSVGA3DD3D9MipmapPlan *plan)
{
    if (plan == NULL || filter < SVGA3D_TEX_FILTER_MIN ||
        filter >= SVGA3D_TEX_FILTER_MAX) {
        return false;
    }

    memset(plan, 0, sizeof(*plan));

    plan->filter = vmsvga3d_d3d9_texture_filter(filter);
    plan->store_filter = true;
    plan->require_associated_context = true;
    plan->create_texture_if_missing = true;
    plan->allow_texture = true;
    plan->allow_cube_texture = true;
    plan->allow_volume_texture = true;
    plan->set_autogen_filter = true;
    plan->filter_debug_assert =
        filter == SVGA3D_TEX_FILTER_FLATCUBIC ||
        filter == SVGA3D_TEX_FILTER_GAUSSIANCUBIC;
    plan->filter_failure_is_fatal = false;
    plan->generate_after_filter_failure = true;
    plan->generate_sublevels = true;

    return true;
}

static bool vmsvga3d_d3d9_transfer_texture(
    const VMSVGA3DD3D9TransferSurface *surface)
{
    return surface->resource_type == VMSVGA3D_D3D9_HOST_RESOURCE_TEXTURE ||
           surface->resource_type == VMSVGA3D_D3D9_HOST_RESOURCE_CUBE_TEXTURE;
}

static bool vmsvga3d_d3d9_transfer_volume(
    const VMSVGA3DD3D9TransferSurface *surface)
{
    return surface->resource_type == VMSVGA3D_D3D9_HOST_RESOURCE_VOLUME_TEXTURE ||
           (surface->surface_flags & SVGA3D_SURFACE_VOLUME) != 0;
}

static bool vmsvga3d_d3d9_transfer_buffer(
    const VMSVGA3DD3D9TransferSurface *surface)
{
    return surface->resource_type == VMSVGA3D_D3D9_HOST_RESOURCE_VERTEX_BUFFER ||
           surface->resource_type == VMSVGA3D_D3D9_HOST_RESOURCE_INDEX_BUFFER;
}

bool vmsvga3d_d3d9_surface_copy_plan(
    const VMSVGA3DD3D9TransferSurface *source,
    const VMSVGA3DD3D9TransferSurface *destination,
    VMSVGA3DD3D9SurfaceCopyPlan *plan)
{
    bool source_gpu;
    bool destination_gpu;

    if (source == NULL || destination == NULL || plan == NULL) {
        return false;
    }

    memset(plan, 0, sizeof(*plan));

    plan->cpu_fallback_allowed = true;
    plan->reject_volume_texture = true;
    plan->require_identical_layout = true;
    plan->skip_identical_self_copy = true;
    plan->require_zero_z = true;

    if (vmsvga3d_d3d9_transfer_volume(source) ||
        vmsvga3d_d3d9_transfer_volume(destination)) {
        plan->execution = VMSVGA3D_D3D9_EXECUTION_CPU_ONLY;
        return true;
    }

    if (source->block_width != destination->block_width ||
        source->block_height != destination->block_height ||
        source->block_depth != destination->block_depth ||
        source->bytes_per_block != destination->bytes_per_block) {
        return false;
    }

    source_gpu = source->resident;
    destination_gpu = destination->resident;

    if (source_gpu && !destination_gpu) {
        if (destination->surface_flags & SVGA3D_SURFACE_HINT_DEPTHSTENCIL) {
            plan->create_destination_depth_target = true;
            destination_gpu = true;
        } else if (destination->surface_flags & SVGA3D_SURFACE_HINT_TEXTURE) {
            plan->create_destination_texture = true;
            destination_gpu = true;
        } else if (destination->surface_flags & SVGA3D_SURFACE_HINT_RENDERTARGET) {
            plan->create_destination_color_target = true;
            destination_gpu = true;
        }
    }

    if (source_gpu && destination_gpu) {
        plan->execution = VMSVGA3D_D3D9_EXECUTION_GPU_PREFERRED;
        plan->flush_source = true;
        plan->flush_destination = true;
        plan->stretch_rect = true;
        plan->stretch_filter = 0; /* D3DTEXF_NONE */
        plan->track_source = true;
        plan->track_destination = true;
        if (source->has_bounce &&
            (source->usage & D3D9_USAGE_RENDERTARGET)) {
            plan->gpu_failure_fallback =
                VMSVGA3D_D3D9_COPY_FALLBACK_READBACK_UPDATE;
        } else if ((source->usage & D3D9_USAGE_RENDERTARGET) == 0 &&
                   (destination->usage & D3D9_USAGE_RENDERTARGET) == 0) {
            plan->gpu_failure_fallback = VMSVGA3D_D3D9_COPY_FALLBACK_LOCK_BOTH;
        }
        return true;
    }

    plan->execution = VMSVGA3D_D3D9_EXECUTION_CPU_ONLY;

    if (source_gpu || destination_gpu) {
        plan->lock_single_gpu_surface = true;
        plan->lock_source_readonly = source_gpu;
        plan->flush_source = source_gpu;
        plan->flush_destination = destination_gpu;
    }

    plan->mark_cpu_destination_dirty = !destination_gpu;

    if (destination_gpu && vmsvga3d_d3d9_transfer_texture(destination) &&
        destination->has_bounce) {
        plan->update_destination_texture = true;
        plan->track_destination = true;
    }

    return true;
}

bool vmsvga3d_d3d9_stretch_blt_plan(
    const VMSVGA3DD3D9TransferSurface *source,
    const VMSVGA3DD3D9TransferSurface *destination,
    SVGA3dStretchBltMode mode, VMSVGA3DD3D9StretchBltPlan *plan)
{
    if (source == NULL || destination == NULL || plan == NULL) {
        return false;
    }

    memset(plan, 0, sizeof(*plan));

    plan->execution = source->resident || destination->resident
                          ? VMSVGA3D_D3D9_EXECUTION_GPU_PREFERRED
                          : VMSVGA3D_D3D9_EXECUTION_CPU_ONLY;
    plan->cpu_fallback_allowed = true;
    plan->require_existing_context = true;
    plan->create_source_texture = !source->resident && destination->resident;
    plan->create_destination_texture = !destination->resident && source->resident;
    plan->reject_volume_texture = true;
    plan->flush_source = true;
    plan->flush_destination = true;
    plan->stretch_rect = true;
    plan->require_zero_z = true;
    plan->track_source = true;
    plan->track_destination = true;

    switch (mode) {
    case SVGA3D_STRETCH_BLT_POINT:
        plan->filter = 1; /* D3DTEXF_POINT */
        break;
    case SVGA3D_STRETCH_BLT_LINEAR:
        plan->filter = 2; /* D3DTEXF_LINEAR */
        break;
    default:
        plan->filter = 0; /* D3DTEXF_NONE */
        plan->filter_debug_assert = true;
        break;
    }

    if (vmsvga3d_d3d9_transfer_volume(source) ||
        vmsvga3d_d3d9_transfer_volume(destination)) {
        plan->execution = VMSVGA3D_D3D9_EXECUTION_CPU_ONLY;
    }

    return true;
}

bool vmsvga3d_d3d9_dma_plan(
    const VMSVGA3DD3D9TransferSurface *surface,
    SVGA3dTransferType transfer, bool first_box,
    VMSVGA3DD3D9DmaPlan *plan)
{
    bool texture;

    if (surface == NULL || plan == NULL ||
        (transfer != SVGA3D_WRITE_HOST_VRAM &&
         transfer != SVGA3D_READ_HOST_VRAM)) {
        return false;
    }

    memset(plan, 0, sizeof(*plan));

    plan->cpu_fallback_allowed = true;
    plan->gmr_transfer = true;
    plan->reject_volume_texture = true;

    if (!surface->resident) {
        if (transfer == SVGA3D_WRITE_HOST_VRAM &&
            (surface->surface_flags & SVGA3D_SURFACE_HINT_TEXTURE) != 0 &&
            (surface->surface_flags &
             (SVGA3D_SURFACE_CUBEMAP | SVGA3D_SURFACE_VOLUME)) == 0) {
            plan->execution = VMSVGA3D_D3D9_EXECUTION_GPU_PREFERRED;
            plan->path = VMSVGA3D_D3D9_DMA_PATH_GPU_SURFACE;
            plan->mark_mipmap_dirty = true;
            plan->mark_surface_dirty = true;
            return true;
        }
        plan->execution = VMSVGA3D_D3D9_EXECUTION_CPU_ONLY;
        plan->path = VMSVGA3D_D3D9_DMA_PATH_CPU_SHADOW;
        if (transfer == SVGA3D_WRITE_HOST_VRAM) {
            plan->mark_mipmap_dirty = true;
            plan->mark_surface_dirty = true;
        }
        return true;
    }

    if (vmsvga3d_d3d9_transfer_buffer(surface)) {
        plan->execution = VMSVGA3D_D3D9_EXECUTION_CPU_ONLY;
        plan->path = VMSVGA3D_D3D9_DMA_PATH_BUFFER_SHADOW;
        if (transfer == SVGA3D_WRITE_HOST_VRAM) {
            plan->mark_mipmap_dirty = true;
            plan->mark_surface_dirty = true;
        }
        return true;
    }

    if (vmsvga3d_d3d9_transfer_volume(surface)) {
        plan->execution = VMSVGA3D_D3D9_EXECUTION_CPU_ONLY;
        plan->path = VMSVGA3D_D3D9_DMA_PATH_CPU_SHADOW;
        return true;
    }

    if (surface->resource_type != VMSVGA3D_D3D9_HOST_RESOURCE_SURFACE &&
        !vmsvga3d_d3d9_transfer_texture(surface)) {
        return false;
    }

    texture = vmsvga3d_d3d9_transfer_texture(surface);
    plan->execution = VMSVGA3D_D3D9_EXECUTION_GPU_PREFERRED;
    plan->path = VMSVGA3D_D3D9_DMA_PATH_GPU_SURFACE;
    plan->flush_surface = true;
    plan->use_bounce_surface = texture && surface->has_bounce;
    plan->lock_readonly = transfer == SVGA3D_READ_HOST_VRAM;
    plan->readback_render_target_first_box =
        transfer == SVGA3D_READ_HOST_VRAM && texture && surface->has_bounce &&
        first_box && (surface->surface_flags & SVGA3D_SURFACE_HINT_RENDERTARGET);
    plan->update_texture_after_write =
        transfer == SVGA3D_WRITE_HOST_VRAM && texture && surface->has_bounce;
    plan->track_after_update = plan->update_texture_after_write;

    return true;
}

bool vmsvga3d_d3d9_screen_blit_plan(
    const VMSVGA3DD3D9TransferSurface *surface, uint32_t destination_screen,
    bool scaling, uint32_t clip_count, VMSVGA3DD3D9ScreenBlitPlan *plan)
{
    bool source_2d;

    if (surface == NULL || plan == NULL) {
        return false;
    }

    memset(plan, 0, sizeof(*plan));

    plan->cpu_fallback_allowed = destination_screen == 0 && !scaling;
    plan->destination_screen = destination_screen;
    plan->source_face = 0;
    plan->source_mipmap = 0;
    plan->clip_count = clip_count;
    plan->clips_relative_to_destination = true;
    plan->no_clips_means_full_destination = true;
    plan->force_source_face0_mip0 = true;
    plan->require_accelerated_screen = true;
    plan->require_2d_source = true;
    plan->supports_scaling = true;
    plan->scaling = scaling;
    plan->filter = 1; /* D3DTEXF_POINT / VBox GL_NEAREST. */
    plan->fallback_to_dma_readback = plan->cpu_fallback_allowed;

    source_2d = (surface->surface_flags &
                 (SVGA3D_SURFACE_CUBEMAP | SVGA3D_SURFACE_VOLUME)) == 0;

    if (!source_2d ||
        surface->resource_type == VMSVGA3D_D3D9_HOST_RESOURCE_CUBE_TEXTURE ||
        surface->resource_type == VMSVGA3D_D3D9_HOST_RESOURCE_VOLUME_TEXTURE ||
        surface->resource_type == VMSVGA3D_D3D9_HOST_RESOURCE_VERTEX_BUFFER ||
        surface->resource_type == VMSVGA3D_D3D9_HOST_RESOURCE_INDEX_BUFFER) {
        plan->execution = VMSVGA3D_D3D9_EXECUTION_CPU_ONLY;
        return true;
    }

    plan->execution = VMSVGA3D_D3D9_EXECUTION_GPU_PREFERRED;
    plan->create_source_texture = !surface->resident;
    plan->flush_source = surface->resident;
    plan->direct_scanout_blit = true;
    plan->track_source = surface->resident;
    plan->update_scanout = true;

    return true;
}

bool vmsvga3d_d3d9_screen_blit_copy_rect(
    const SVGA3dCopyRect *rect, VMSVGA3DD3D9Rect *source,
    VMSVGA3DD3D9Rect *destination)
{
    uint64_t source_right;
    uint64_t source_bottom;
    uint64_t destination_right;
    uint64_t destination_bottom;

    if (rect == NULL || source == NULL || destination == NULL) {
        return false;
    }

    source_right = (uint64_t)rect->srcx + rect->w;
    source_bottom = (uint64_t)rect->srcy + rect->h;
    destination_right = (uint64_t)rect->x + rect->w;
    destination_bottom = (uint64_t)rect->y + rect->h;

    if (source_right > INT32_MAX || source_bottom > INT32_MAX ||
        destination_right > INT32_MAX || destination_bottom > INT32_MAX) {
        return false;
    }

    source->left = (int32_t)rect->srcx;
    source->top = (int32_t)rect->srcy;
    source->right = (int32_t)source_right;
    source->bottom = (int32_t)source_bottom;
    destination->left = (int32_t)rect->x;
    destination->top = (int32_t)rect->y;
    destination->right = (int32_t)destination_right;
    destination->bottom = (int32_t)destination_bottom;

    return true;
}

bool vmsvga3d_d3d9_present_plan(
    const VMSVGA3DD3D9TransferSurface *surface, uint32_t rect_count,
    uint32_t screen_width, uint32_t screen_height,
    VMSVGA3DD3D9PresentPlan *plan)
{
    if (surface == NULL || plan == NULL || screen_width == 0 ||
        screen_height == 0) {
        return false;
    }

    memset(plan, 0, sizeof(*plan));

    plan->cpu_fallback_allowed = true;
    plan->destination_screen = 0;
    plan->source_face = 0;
    plan->source_mipmap = 0;
    plan->input_rect_count = rect_count;
    plan->effective_rect_count = rect_count != 0 ? rect_count : 1;
    plan->synthesize_full_screen_rect = rect_count == 0;

    if (plan->synthesize_full_screen_rect) {
        plan->full_screen_rect.x = 0;
        plan->full_screen_rect.y = 0;
        plan->full_screen_rect.w = screen_width;
        plan->full_screen_rect.h = screen_height;
        plan->full_screen_rect.srcx = 0;
        plan->full_screen_rect.srcy = 0;
    }

    /* VBox's legacy D3D9 SurfaceBlitToScreen callback returns
     * VERR_NOT_IMPLEMENTED.  Preserve its DMA readback as the fallback, but
     * prefer a direct GPU screen blit when the final runtime can provide one. */
    plan->legacy_d3d9_screen_blit_unimplemented = true;

    if (!vmsvga3d_d3d9_screen_blit_plan(surface, 0, false, 0,
                                        &plan->screen_blit)) {
        return false;
    }

    plan->prefer_direct_screen_blit =
        plan->screen_blit.execution == VMSVGA3D_D3D9_EXECUTION_GPU_PREFERRED;
    plan->use_surface_dma_readback = true;
    plan->transfer = SVGA3D_READ_HOST_VRAM;
    plan->one_dma_per_rect = true;
    plan->dma_first_box_each_rect = true;
    plan->update_screen_after_each_rect = true;

    if (!vmsvga3d_d3d9_dma_plan(surface, SVGA3D_READ_HOST_VRAM, true,
                                 &plan->dma)) {
        return false;
    }

    plan->execution = plan->prefer_direct_screen_blit
                          ? VMSVGA3D_D3D9_EXECUTION_GPU_PREFERRED
                          : plan->dma.execution;

    return true;
}

bool vmsvga3d_d3d9_present_dma_box(const SVGA3dCopyRect *rect,
                                     SVGA3dCopyBox *box)
{
    if (rect == NULL || box == NULL) {
        return false;
    }

    memset(box, 0, sizeof(*box));

    /* SurfaceDMA names its copy-box source after the guest image even for a
     * READ_HOST_VRAM transfer.  PRESENT therefore places the host source in
     * x/y and the screen destination in srcx/srcy, exactly as VBox does. */
    box->x = rect->srcx;
    box->y = rect->srcy;
    box->z = 0;
    box->w = rect->w;
    box->h = rect->h;
    box->d = 1;
    box->srcx = rect->x;
    box->srcy = rect->y;
    box->srcz = 0;

    return true;
}

bool vmsvga3d_d3d9_present_readback_plan(
    VMSVGA3DD3D9PresentReadbackPlan *plan)
{
    if (plan == NULL) {
        return false;
    }

    memset(plan, 0, sizeof(*plan));

    plan->execution = VMSVGA3D_D3D9_EXECUTION_GPU_PREFERRED;
    plan->cpu_fallback_allowed = true;
    plan->destination_screen = 0;
    plan->readback_last_presented_content = true;
    plan->write_cpu_framebuffer = true;
    plan->clip_to_screen = true;
    plan->update_screen = false;
    plan->cpu_fallback_is_noop = true;
    plan->unavailable_requires_cpu_coherent = true;

    return true;
}

bool vmsvga3d_d3d9_query_plan(SVGA3dQueryType type,
                               VMSVGA3DD3D9QueryPlan *plan)
{
    if (plan == NULL || type != SVGA3D_QUERYTYPE_OCCLUSION) {
        return false;
    }

    plan->query_type = 9;    /* D3DQUERYTYPE_OCCLUSION */
    plan->issue_begin = 2;   /* D3DISSUE_BEGIN */
    plan->issue_end = 1;     /* D3DISSUE_END */
    plan->getdata_flags = 1; /* D3DGETDATA_FLUSH */
    plan->result_size = sizeof(uint32_t);
    plan->wait_until_ready = true; /* Loop while GetData returns S_FALSE. */

    return true;
}

bool vmsvga3d_d3d9_primitive_type(SVGA3dPrimitiveType type,
                                   uint32_t primitive_count,
                                   uint32_t *d3d_primitive)
{
    if (d3d_primitive == NULL) {
        return false;
    }

    switch (type) {
    case SVGA3D_PRIMITIVE_TRIANGLELIST:
        *d3d_primitive = D3D9_PT_TRIANGLELIST;
        break;
    case SVGA3D_PRIMITIVE_POINTLIST:
        *d3d_primitive = D3D9_PT_POINTLIST;
        break;
    case SVGA3D_PRIMITIVE_LINELIST:
        *d3d_primitive = D3D9_PT_LINELIST;
        break;
    case SVGA3D_PRIMITIVE_LINESTRIP:
        *d3d_primitive = D3D9_PT_LINESTRIP;
        break;
    case SVGA3D_PRIMITIVE_TRIANGLESTRIP:
        *d3d_primitive = D3D9_PT_TRIANGLESTRIP;
        break;
    case SVGA3D_PRIMITIVE_TRIANGLEFAN:
        *d3d_primitive = D3D9_PT_TRIANGLEFAN;
        break;
    default:
        return false;
    }

    if (primitive_count == 1 &&
        (*d3d_primitive == D3D9_PT_TRIANGLESTRIP ||
         *d3d_primitive == D3D9_PT_TRIANGLEFAN)) {
        *d3d_primitive = D3D9_PT_TRIANGLELIST;
    }

    return true;
}

VMSVGA3DD3D9ShaderStage vmsvga3d_d3d9_shader_stage(SVGA3dShaderType type)
{
    switch (type) {
    case SVGA3D_SHADERTYPE_VS:
        return VMSVGA3D_D3D9_SHADER_STAGE_VERTEX;
    case SVGA3D_SHADERTYPE_PS:
        return VMSVGA3D_D3D9_SHADER_STAGE_PIXEL;
    default:
        return VMSVGA3D_D3D9_SHADER_STAGE_INVALID;
    }
}

VMSVGA3DD3D9ShaderConstTarget
vmsvga3d_d3d9_shader_const_target(SVGA3dShaderType type,
                                   SVGA3dShaderConstType ctype)
{
    if (type == SVGA3D_SHADERTYPE_VS) {
        switch (ctype) {
        case SVGA3D_CONST_TYPE_FLOAT:
            return VMSVGA3D_D3D9_CONST_TARGET_VS_FLOAT;
        case SVGA3D_CONST_TYPE_INT:
            return VMSVGA3D_D3D9_CONST_TARGET_VS_INT;
        case SVGA3D_CONST_TYPE_BOOL:
            return VMSVGA3D_D3D9_CONST_TARGET_VS_BOOL;
        default:
            return VMSVGA3D_D3D9_CONST_TARGET_INVALID;
        }
    }

    if (type == SVGA3D_SHADERTYPE_PS) {
        switch (ctype) {
        case SVGA3D_CONST_TYPE_FLOAT:
            return VMSVGA3D_D3D9_CONST_TARGET_PS_FLOAT;
        case SVGA3D_CONST_TYPE_INT:
            return VMSVGA3D_D3D9_CONST_TARGET_PS_INT;
        case SVGA3D_CONST_TYPE_BOOL:
            return VMSVGA3D_D3D9_CONST_TARGET_PS_BOOL;
        default:
            return VMSVGA3D_D3D9_CONST_TARGET_INVALID;
        }
    }

    return VMSVGA3D_D3D9_CONST_TARGET_INVALID;
}

enum {
    D3D9_SHADER_VS_TYPE = 0xFFFEu,
    D3D9_SHADER_PS_TYPE = 0xFFFFu,
    D3D9_SHADER_OP_MOV = 0x0001u,
    D3D9_SHADER_OP_ADD = 0x0002u,
    D3D9_SHADER_OP_SUB = 0x0003u,
    D3D9_SHADER_OP_MAD = 0x0004u,
    D3D9_SHADER_OP_MUL = 0x0005u,
    D3D9_SHADER_OP_RCP = 0x0006u,
    D3D9_SHADER_OP_RSQ = 0x0007u,
    D3D9_SHADER_OP_MIN = 0x000Au,
    D3D9_SHADER_OP_MAX = 0x000Bu,
    D3D9_SHADER_OP_SLT = 0x000Cu,
    D3D9_SHADER_OP_SGE = 0x000Du,
    D3D9_SHADER_OP_EXP = 0x000Eu,
    D3D9_SHADER_OP_LOG = 0x000Fu,
    D3D9_SHADER_OP_LRP = 0x0012u,
    D3D9_SHADER_OP_FRC = 0x0013u,
    D3D9_SHADER_OP_M4X4 = 0x0014u,
    D3D9_SHADER_OP_M4X3 = 0x0015u,
    D3D9_SHADER_OP_M3X4 = 0x0016u,
    D3D9_SHADER_OP_M3X3 = 0x0017u,
    D3D9_SHADER_OP_M3X2 = 0x0018u,
    D3D9_SHADER_OP_DCL = 0x001Fu,
    D3D9_SHADER_OP_DEFB = 0x002Fu,
    D3D9_SHADER_OP_DEFI = 0x0030u,
    D3D9_SHADER_OP_EXPP = 0x004Eu,
    D3D9_SHADER_OP_LOGP = 0x004Fu,
    D3D9_SHADER_OP_DEF = 0x0051u,
    D3D9_SHADER_OP_COMMENT = 0xFFFEu,
    D3D9_SHADER_OP_END = 0xFFFFu,
    D3D9_SHADER_REG_TEMP = 0u,
    D3D9_SHADER_REG_INPUT = 1u,
    D3D9_SHADER_REG_ADDR = 3u,
    D3D9_SHADER_REG_RASTOUT = 4u,
    D3D9_SHADER_REG_COLOROUT = 8u,
    D3D9_SHADER_REG_SAMPLER = 10u,
    D3D9_SHADER_RASTOUT_FOG = 1u,
    D3D9_SHADER_RASTOUT_PTS = 2u,
    D3D9_SHADER_SAMP_2D = 2u,
    D3D9_SHADER_SAMP_2D_SHADOW = 6u,
    D3D9_SHADER_PARAM_BIT = 0x80000000u,
    D3D9_SHADER_RELADDR_BIT = 0x00002000u,
    D3D9_SHADER_INST_SIZE_MASK = 0x0F000000u,
    D3D9_SHADER_WRITEMASK_MASK = 0x000F0000u,
    D3D9_SHADER_WRITEMASK_X = 0x00010000u,
    D3D9_SHADER_WRITEMASK_XY = 0x00030000u,
    D3D9_SHADER_WRITEMASK_XYZ = 0x00070000u,
    D3D9_SHADER_WRITEMASK_ALL = 0x000F0000u,
    D3D9_SHADER_DSTMOD_PARTIALPRECISION = 0x00200000u,
    D3D9_SHADER_SWIZZLE_SHIFT = 16u,
    D3D9_SHADER_SWIZZLE_MASK = 0x00FF0000u,
    D3D9_SHADER_SWIZZLE_NONE = 0xE4u,
    D3D9_SHADER_SWIZZLE_WWWW = 0xFFu,
    D3D9_SHADER_MAX_VS_INPUTS = 16u,
    D3D9_SHADER_MAX_VS_TEMPS = 12u,
};

static uint32_t vmsvga3d_d3d9_shader_reg_type(uint32_t token)
{
    return ((token >> 28) & 0x7u) | (((token >> 11) & 0x3u) << 3);
}

static bool vmsvga3d_d3d9_shader_swizzle_is_replicate(uint32_t swiz)
{
    return swiz == 0x00u || swiz == 0x55u || swiz == 0xAAu || swiz == 0xFFu;
}

static bool vmsvga3d_d3d9_shader_op_is_scalar_src(uint32_t op)
{
    return op == D3D9_SHADER_OP_RCP || op == D3D9_SHADER_OP_RSQ ||
           op == D3D9_SHADER_OP_EXP || op == D3D9_SHADER_OP_LOG ||
           op == D3D9_SHADER_OP_EXPP || op == D3D9_SHADER_OP_LOGP;
}

static bool vmsvga3d_d3d9_shader_op_is_componentwise(uint32_t op)
{
    return op == D3D9_SHADER_OP_MOV || op == D3D9_SHADER_OP_ADD ||
           op == D3D9_SHADER_OP_SUB || op == D3D9_SHADER_OP_MAD ||
           op == D3D9_SHADER_OP_MUL || op == D3D9_SHADER_OP_MIN ||
           op == D3D9_SHADER_OP_MAX || op == D3D9_SHADER_OP_SLT ||
           op == D3D9_SHADER_OP_SGE || op == D3D9_SHADER_OP_LRP ||
           op == D3D9_SHADER_OP_FRC;
}

static bool vmsvga3d_d3d9_shader_op_is_matrix(uint32_t op)
{
    return op == D3D9_SHADER_OP_M4X4 || op == D3D9_SHADER_OP_M4X3 ||
           op == D3D9_SHADER_OP_M3X4 || op == D3D9_SHADER_OP_M3X3 ||
           op == D3D9_SHADER_OP_M3X2;
}

static uint32_t vmsvga3d_d3d9_shader_matrix_rows(uint32_t op)
{
    switch (op) {
    case D3D9_SHADER_OP_M4X4:
    case D3D9_SHADER_OP_M3X4:
        return 4u;
    case D3D9_SHADER_OP_M4X3:
    case D3D9_SHADER_OP_M3X3:
        return 3u;
    case D3D9_SHADER_OP_M3X2:
        return 2u;
    default:
        return 0u;
    }
}

static void vmsvga3d_d3d8_reg_semantic(uint32_t reg, uint32_t *usage,
                                       uint32_t *usage_index)
{
    static const uint8_t d3d8_usages[D3D9_SHADER_MAX_VS_INPUTS] = {
        SVGA3D_DECLUSAGE_POSITION,
        SVGA3D_DECLUSAGE_BLENDWEIGHT,
        SVGA3D_DECLUSAGE_BLENDINDICES,
        SVGA3D_DECLUSAGE_NORMAL,
        SVGA3D_DECLUSAGE_PSIZE,
        SVGA3D_DECLUSAGE_COLOR,
        SVGA3D_DECLUSAGE_COLOR,
        SVGA3D_DECLUSAGE_TEXCOORD,
        SVGA3D_DECLUSAGE_TEXCOORD,
        SVGA3D_DECLUSAGE_TEXCOORD,
        SVGA3D_DECLUSAGE_TEXCOORD,
        SVGA3D_DECLUSAGE_TEXCOORD,
        SVGA3D_DECLUSAGE_TEXCOORD,
        SVGA3D_DECLUSAGE_TEXCOORD,
        SVGA3D_DECLUSAGE_TEXCOORD,
        SVGA3D_DECLUSAGE_POSITION,
    };
    static const uint8_t d3d8_indices[D3D9_SHADER_MAX_VS_INPUTS] = {
        0u, 0u, 0u, 0u, 0u, 0u, 1u,
        0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 1u,
    };

    if (reg < D3D9_SHADER_MAX_VS_INPUTS) {
        *usage = d3d8_usages[reg];
        *usage_index = d3d8_indices[reg];
    } else {
        *usage = SVGA3D_DECLUSAGE_TEXCOORD;
        *usage_index = reg & 0xFu;
    }
}

static bool vmsvga3d_d3d9_vertex_decls_have(
    const SVGA3dVertexDecl *vertex_decls, uint32_t vertex_decl_count,
    uint32_t usage, uint32_t usage_index)
{
    uint32_t i;

    for (i = 0; i < vertex_decl_count; i++) {
        if ((uint32_t)vertex_decls[i].identity.usage == usage &&
            vertex_decls[i].identity.usageIndex == usage_index) {
            return true;
        }
    }

    return false;
}

static uint32_t vmsvga3d_d3d9_shader_inst_params(const uint32_t *src,
                                                 uint32_t src_dwords,
                                                 uint32_t pos, uint32_t major,
                                                 uint32_t inst)
{
    uint32_t op = inst & 0xFFFFu;
    uint32_t inst_size = (inst >> 24) & 0xFu;
    uint32_t count = 0;

    if (op == D3D9_SHADER_OP_DCL) {
        return (major >= 2u && inst_size != 0u) ? inst_size : 2u;
    }
    if (op == D3D9_SHADER_OP_DEF || op == D3D9_SHADER_OP_DEFI) {
        return (major >= 2u && inst_size != 0u) ? inst_size : 5u;
    }
    if (op == D3D9_SHADER_OP_DEFB) {
        return (major >= 2u && inst_size != 0u) ? inst_size : 2u;
    }
    if (major >= 2u && inst_size != 0u) {
        return inst_size;
    }

    while (pos + 1u + count < src_dwords &&
           (src[pos + 1u + count] & D3D9_SHADER_PARAM_BIT) != 0u) {
        count++;
    }
    return count;
}

/*
 * Pick a scratch temporary register rT (0..11) to break a D3D8-legal
 * matrix macro destination/source0 alias (e.g. `m3x3 r3, r3, c5`), which
 * D3D9 CreateVertexShader() rejects with D3DERR_INVALIDCALL.
 * Prefers a globally unused r#; for straight-line vs_1_x shaders (no
 * control flow), falls back to a temp that is provably dead after the op.
 */
static uint32_t vmsvga3d_d3d9_shader_pick_matrix_scratch(
    const uint32_t *src, uint32_t end_pos, uint32_t after_pos, uint32_t major,
    uint32_t used_temps_mask, uint32_t dst_num, uint32_t src1_tok, uint32_t op)
{
    const uint32_t all_temps_mask = (UINT32_C(1) << D3D9_SHADER_MAX_VS_TEMPS) - 1u;
    uint32_t forbidden_mask = 0u;
    uint32_t candidate_mask;
    uint32_t reg;

    if (dst_num < D3D9_SHADER_MAX_VS_TEMPS) {
        forbidden_mask |= UINT32_C(1) << dst_num;
    }
    if (vmsvga3d_d3d9_shader_reg_type(src1_tok) == D3D9_SHADER_REG_TEMP) {
        uint32_t src1_num = src1_tok & 0x7FFu;
        uint32_t rows = vmsvga3d_d3d9_shader_matrix_rows(op);
        uint32_t r;

        for (r = 0; r < rows; r++) {
            if (src1_num + r < D3D9_SHADER_MAX_VS_TEMPS) {
                forbidden_mask |= UINT32_C(1) << (src1_num + r);
            }
        }
    }

    candidate_mask = (~used_temps_mask) & (~forbidden_mask) & all_temps_mask;
    if (candidate_mask != 0u) {
        for (reg = 0; reg < D3D9_SHADER_MAX_VS_TEMPS; reg++) {
            if ((candidate_mask & (UINT32_C(1) << reg)) != 0u) {
                return reg;
            }
        }
    }

    /* Straight-line vs_1_x liveness fallback when all 12 temps are referenced. */
    if (major == 1u) {
        uint32_t live_mask = 0u;
        uint32_t killed_mask = 0u;
        uint32_t scan = after_pos;

        while (scan < end_pos) {
            uint32_t s_inst = src[scan];
            uint32_t s_op = s_inst & 0xFFFFu;
            uint32_t s_params;
            uint32_t k;

            if (s_op == D3D9_SHADER_OP_END) {
                break;
            }
            if (s_op == D3D9_SHADER_OP_COMMENT) {
                uint32_t comment_dwords = (s_inst >> 16) & 0x7FFFu;
                if (comment_dwords > end_pos - scan - 1u) {
                    return D3D9_SHADER_MAX_VS_TEMPS;
                }
                scan += 1u + comment_dwords;
                continue;
            }

            s_params = vmsvga3d_d3d9_shader_inst_params(src, end_pos, scan,
                                                         major, s_inst);
            if (s_params > end_pos - scan - 1u) {
                return D3D9_SHADER_MAX_VS_TEMPS;
            }

            if (s_op != D3D9_SHADER_OP_DCL && s_op != D3D9_SHADER_OP_DEF &&
                s_op != D3D9_SHADER_OP_DEFI && s_op != D3D9_SHADER_OP_DEFB &&
                s_params >= 1u) {
                /* Inspect source reads before destination writes. */
                for (k = 1u; k < s_params; k++) {
                    uint32_t tok = src[scan + 1u + k];
                    if (vmsvga3d_d3d9_shader_reg_type(tok) ==
                        D3D9_SHADER_REG_TEMP) {
                        uint32_t rn = tok & 0x7FFu;
                        uint32_t rows = (k == 2u &&
                                         vmsvga3d_d3d9_shader_op_is_matrix(s_op))
                                            ? vmsvga3d_d3d9_shader_matrix_rows(s_op)
                                            : 1u;
                        uint32_t r;

                        for (r = 0; r < rows; r++) {
                            if (rn + r < D3D9_SHADER_MAX_VS_TEMPS) {
                                uint32_t bit = UINT32_C(1) << (rn + r);
                                if ((killed_mask & bit) == 0u) {
                                    live_mask |= bit;
                                }
                            }
                        }
                    }
                }
                {
                    uint32_t dtok = src[scan + 1u];
                    if (vmsvga3d_d3d9_shader_reg_type(dtok) ==
                        D3D9_SHADER_REG_TEMP) {
                        uint32_t rn = dtok & 0x7FFu;
                        uint32_t wm = dtok & D3D9_SHADER_WRITEMASK_MASK;
                        if (rn < D3D9_SHADER_MAX_VS_TEMPS &&
                            (wm == 0u || wm == D3D9_SHADER_WRITEMASK_ALL)) {
                            killed_mask |= UINT32_C(1) << rn;
                        }
                    }
                }
            }
            scan += 1u + s_params;
        }

        candidate_mask = (~(live_mask | forbidden_mask)) & all_temps_mask;
        for (reg = 0; reg < D3D9_SHADER_MAX_VS_TEMPS; reg++) {
            if ((candidate_mask & (UINT32_C(1) << reg)) != 0u) {
                return reg;
            }
        }
    }

    return D3D9_SHADER_MAX_VS_TEMPS;
}

bool vmsvga3d_d3d9_normalize_legacy_shader_bytecode(
    VMSVGA3DD3D9ShaderStage stage, const uint32_t *src, uint32_t src_dwords,
    const SVGA3dVertexDecl *vertex_decls, uint32_t vertex_decl_count,
    uint32_t *dst, uint32_t dst_capacity, uint32_t *out_dwords)
{
    uint32_t version;
    uint32_t type;
    uint32_t major;
    uint32_t minor;
    uint32_t pos;
    uint32_t end_pos = src_dwords;
    uint32_t out_len = 0;
    uint32_t used_inputs_mask = 0;
    uint32_t declared_inputs_mask = 0;
    uint32_t used_temps_mask = 0;
    uint32_t missing_inputs;
    uint16_t used_semantics[16];
    uint8_t synth_usage[D3D9_SHADER_MAX_VS_INPUTS];
    uint8_t synth_index[D3D9_SHADER_MAX_VS_INPUTS];
    bool synth_assigned[D3D9_SHADER_MAX_VS_INPUTS];

    if (src == NULL || dst == NULL || out_dwords == NULL ||
        src_dwords < 2u || dst_capacity < 2u) {
        return false;
    }

    version = src[0];
    type = (version >> 16) & 0xFFFFu;
    major = (version >> 8) & 0xFFu;
    minor = version & 0xFFu;

    if (stage == VMSVGA3D_D3D9_SHADER_STAGE_VERTEX) {
        if (type != D3D9_SHADER_VS_TYPE) {
            return false;
        }
        if (major == 1u && minor == 0u) {
            version = (D3D9_SHADER_VS_TYPE << 16) | 0x0101u;
            minor = 1u;
        }
    } else if (stage == VMSVGA3D_D3D9_SHADER_STAGE_PIXEL) {
        if (type != D3D9_SHADER_PS_TYPE) {
            return false;
        }
        if (major == 1u && minor == 0u) {
            version = (D3D9_SHADER_PS_TYPE << 16) | 0x0101u;
            minor = 1u;
        }
    } else {
        return false;
    }

    memset(used_semantics, 0, sizeof(used_semantics));
    memset(synth_usage, 0, sizeof(synth_usage));
    memset(synth_index, 0, sizeof(synth_index));
    memset(synth_assigned, 0, sizeof(synth_assigned));

    /* Pass 1: validate token stream bounds and collect declared/used inputs. */
    pos = 1u;
    while (pos < src_dwords) {
        uint32_t inst = src[pos];
        uint32_t op = inst & 0xFFFFu;
        uint32_t param_count;
        uint32_t k;

        if (op == D3D9_SHADER_OP_END) {
            end_pos = pos;
            break;
        }
        if (op == D3D9_SHADER_OP_COMMENT) {
            uint32_t comment_dwords = (inst >> 16) & 0x7FFFu;
            if (comment_dwords > src_dwords - pos - 1u) {
                return false;
            }
            pos += 1u + comment_dwords;
            continue;
        }

        param_count = vmsvga3d_d3d9_shader_inst_params(src, src_dwords, pos,
                                                       major, inst);
        if (param_count > src_dwords - pos - 1u) {
            return false;
        }

        if (op == D3D9_SHADER_OP_DCL && param_count >= 2u) {
            uint32_t semantic = src[pos + 1u];
            uint32_t dest = src[pos + 2u];
            uint32_t reg_type = vmsvga3d_d3d9_shader_reg_type(dest);
            uint32_t reg_num = dest & 0x7FFu;

            if (stage == VMSVGA3D_D3D9_SHADER_STAGE_VERTEX &&
                reg_type == D3D9_SHADER_REG_INPUT &&
                reg_num < D3D9_SHADER_MAX_VS_INPUTS) {
                uint32_t usage = semantic & 0x1Fu;
                uint32_t usage_index = (semantic >> 16) & 0xFu;

                declared_inputs_mask |= UINT32_C(1) << reg_num;
                if (usage < 16u) {
                    used_semantics[usage] |= (uint16_t)(1u << usage_index);
                }
            }
        } else if (stage == VMSVGA3D_D3D9_SHADER_STAGE_VERTEX &&
                   op != D3D9_SHADER_OP_DEF &&
                   op != D3D9_SHADER_OP_DEFI &&
                   op != D3D9_SHADER_OP_DEFB) {
            for (k = 0; k < param_count; k++) {
                uint32_t tok = src[pos + 1u + k];
                uint32_t reg_type = vmsvga3d_d3d9_shader_reg_type(tok);
                uint32_t reg_num = tok & 0x7FFu;

                if (reg_type == D3D9_SHADER_REG_INPUT &&
                    reg_num < D3D9_SHADER_MAX_VS_INPUTS) {
                    used_inputs_mask |= UINT32_C(1) << reg_num;
                } else if (reg_type == D3D9_SHADER_REG_TEMP &&
                           reg_num < D3D9_SHADER_MAX_VS_TEMPS) {
                    uint32_t rows = (k == 2u &&
                                     vmsvga3d_d3d9_shader_op_is_matrix(op))
                                        ? vmsvga3d_d3d9_shader_matrix_rows(op)
                                        : 1u;
                    uint32_t r;

                    for (r = 0; r < rows; r++) {
                        if (reg_num + r < D3D9_SHADER_MAX_VS_TEMPS) {
                            used_temps_mask |= UINT32_C(1) << (reg_num + r);
                        }
                    }
                }
            }
        }

        pos += 1u + param_count;
    }

    dst[out_len++] = version;

    /*
     * Direct3D 8 vs_1_0 / vs_1_1 shaders do not embed dcl_* instructions
     * because D3D8 bound input registers via the separate declaration handle.
     * Direct3D 9 CreateVertexShader() rejects vs_1_1 shaders that read v#
     * registers without matching dcl instructions.
     */
    missing_inputs = (stage == VMSVGA3D_D3D9_SHADER_STAGE_VERTEX &&
                      major == 1u)
                         ? (used_inputs_mask & ~declared_inputs_mask)
                         : 0u;
    if (missing_inputs != 0u) {
        uint32_t score_d3d8 = 0;
        uint32_t score_texcoord = 0;
        bool use_texcoord = false;
        uint32_t reg;

        if (vertex_decls != NULL && vertex_decl_count != 0u) {
            for (reg = 0; reg < D3D9_SHADER_MAX_VS_INPUTS; reg++) {
                uint32_t u, idx;

                if ((missing_inputs & (UINT32_C(1) << reg)) == 0u) {
                    continue;
                }
                vmsvga3d_d3d8_reg_semantic(reg, &u, &idx);
                if (vmsvga3d_d3d9_vertex_decls_have(vertex_decls,
                                                    vertex_decl_count, u,
                                                    idx)) {
                    score_d3d8++;
                }
                if (vmsvga3d_d3d9_vertex_decls_have(vertex_decls,
                                                    vertex_decl_count,
                                                    SVGA3D_DECLUSAGE_TEXCOORD,
                                                    reg)) {
                    score_texcoord++;
                }
            }
            use_texcoord = score_texcoord > score_d3d8;
        }

        /* Pass A: claim exact matches present in the draw's vertex decls. */
        if (vertex_decls != NULL && vertex_decl_count != 0u) {
            for (reg = 0; reg < D3D9_SHADER_MAX_VS_INPUTS; reg++) {
                uint32_t u, idx;

                if ((missing_inputs & (UINT32_C(1) << reg)) == 0u) {
                    continue;
                }
                if (use_texcoord) {
                    u = SVGA3D_DECLUSAGE_TEXCOORD;
                    idx = reg;
                } else {
                    vmsvga3d_d3d8_reg_semantic(reg, &u, &idx);
                }
                if (u < 16u && idx < 16u &&
                    (used_semantics[u] & (uint16_t)(1u << idx)) == 0u &&
                    vmsvga3d_d3d9_vertex_decls_have(vertex_decls,
                                                    vertex_decl_count, u,
                                                    idx)) {
                    synth_usage[reg] = (uint8_t)u;
                    synth_index[reg] = (uint8_t)idx;
                    synth_assigned[reg] = true;
                    used_semantics[u] |= (uint16_t)(1u << idx);
                }
            }
        }

        /* Pass B: assign remaining inputs to unclaimed decls or defaults. */
        for (reg = 0; reg < D3D9_SHADER_MAX_VS_INPUTS; reg++) {
            uint32_t u = 0, idx = 0;
            bool picked = false;
            uint32_t i;

            if ((missing_inputs & (UINT32_C(1) << reg)) == 0u ||
                synth_assigned[reg]) {
                continue;
            }

            if (vertex_decls != NULL) {
                for (i = 0; i < vertex_decl_count; i++) {
                    uint32_t du = (uint32_t)vertex_decls[i].identity.usage;
                    uint32_t di = vertex_decls[i].identity.usageIndex;

                    if (du < SVGA3D_DECLUSAGE_MAX && du < 16u && di < 16u &&
                        (used_semantics[du] & (uint16_t)(1u << di)) == 0u) {
                        u = du;
                        idx = di;
                        picked = true;
                        break;
                    }
                }
            }

            if (!picked) {
                if (use_texcoord) {
                    u = SVGA3D_DECLUSAGE_TEXCOORD;
                    idx = reg;
                } else {
                    vmsvga3d_d3d8_reg_semantic(reg, &u, &idx);
                }
                if (u < 16u && idx < 16u &&
                    (used_semantics[u] & (uint16_t)(1u << idx)) != 0u) {
                    for (i = 0; i < 16u; i++) {
                        if ((used_semantics[SVGA3D_DECLUSAGE_TEXCOORD] &
                             (uint16_t)(1u << i)) == 0u) {
                            u = SVGA3D_DECLUSAGE_TEXCOORD;
                            idx = i;
                            break;
                        }
                    }
                }
            }

            synth_usage[reg] = (uint8_t)u;
            synth_index[reg] = (uint8_t)idx;
            synth_assigned[reg] = true;
            if (u < 16u && idx < 16u) {
                used_semantics[u] |= (uint16_t)(1u << idx);
            }
        }

        for (reg = 0; reg < D3D9_SHADER_MAX_VS_INPUTS; reg++) {
            if (!synth_assigned[reg]) {
                continue;
            }
            if (out_len + 3u >= dst_capacity) {
                return false;
            }
            dst[out_len++] = D3D9_SHADER_OP_DCL;
            dst[out_len++] = D3D9_SHADER_PARAM_BIT |
                             ((uint32_t)synth_usage[reg] & 0x1Fu) |
                             (((uint32_t)synth_index[reg] & 0xFu) << 16);
            dst[out_len++] = D3D9_SHADER_PARAM_BIT |
                             (D3D9_SHADER_REG_INPUT << 28) |
                             D3D9_SHADER_WRITEMASK_ALL | reg;
        }
    }

    /* Pass 2: emit normalized instructions up to END. */
    pos = 1u;
    if (stage == VMSVGA3D_D3D9_SHADER_STAGE_PIXEL && major >= 2u) {
        uint32_t preamble_end = 1u;
        bool saw_def = false;
        bool reorder_ps_preamble = false;

        while (preamble_end < end_pos) {
            uint32_t inst = src[preamble_end];
            uint32_t op = inst & 0xFFFFu;
            uint32_t param_count;

            if (op == D3D9_SHADER_OP_COMMENT) {
                preamble_end += 1u + ((inst >> 16) & 0x7FFFu);
                continue;
            }
            if (op != D3D9_SHADER_OP_DCL && op != D3D9_SHADER_OP_DEF &&
                op != D3D9_SHADER_OP_DEFI && op != D3D9_SHADER_OP_DEFB) {
                break;
            }
            param_count = vmsvga3d_d3d9_shader_inst_params(
                src, end_pos, preamble_end, major, inst);
            if (param_count > end_pos - preamble_end - 1u) {
                return false;
            }
            if (op == D3D9_SHADER_OP_DCL) {
                if (saw_def) {
                    reorder_ps_preamble = true;
                }
            } else {
                saw_def = true;
            }
            preamble_end += 1u + param_count;
        }

        if (reorder_ps_preamble) {
            uint32_t phase;

            /*
             * Some strict D3D9 validators reject ps_2_0+ shaders that place
             * def/defi/defb before dcl.  Emit all preamble dcl instructions
             * first, then comments/defs, preserving relative order.
             */
            for (phase = 0; phase < 2u; phase++) {
                uint32_t scan = 1u;

                while (scan < preamble_end) {
                    uint32_t inst = src[scan];
                    uint32_t op = inst & 0xFFFFu;
                    uint32_t param_count;
                    uint32_t total;
                    uint32_t k;

                    if (op == D3D9_SHADER_OP_COMMENT) {
                        total = 1u + ((inst >> 16) & 0x7FFFu);
                        if (phase == 1u) {
                            if (out_len + total >= dst_capacity) {
                                return false;
                            }
                            memcpy(&dst[out_len], &src[scan],
                                   (size_t)total * sizeof(uint32_t));
                            out_len += total;
                        }
                        scan += total;
                        continue;
                    }

                    param_count = vmsvga3d_d3d9_shader_inst_params(
                        src, preamble_end, scan, major, inst);
                    if (param_count > preamble_end - scan - 1u) {
                        return false;
                    }
                    total = 1u + param_count;

                    if (phase == 0u && op == D3D9_SHADER_OP_DCL) {
                        if (out_len + total >= dst_capacity) {
                            return false;
                        }
                        dst[out_len++] = inst;
                        if (param_count >= 2u) {
                            uint32_t semantic = src[scan + 1u] |
                                                D3D9_SHADER_PARAM_BIT;
                            uint32_t dest = src[scan + 2u] |
                                            D3D9_SHADER_PARAM_BIT;
                            uint32_t reg_type =
                                vmsvga3d_d3d9_shader_reg_type(dest);

                            if (reg_type == D3D9_SHADER_REG_SAMPLER &&
                                ((semantic >> 27) & 0xFu) ==
                                    D3D9_SHADER_SAMP_2D_SHADOW) {
                                semantic = (semantic & ~(0xFu << 27)) |
                                           (D3D9_SHADER_SAMP_2D << 27);
                            }
                            dest &= ~D3D9_SHADER_DSTMOD_PARTIALPRECISION;
                            dst[out_len++] = semantic;
                            dst[out_len++] = dest;
                            for (k = 2u; k < param_count; k++) {
                                dst[out_len++] = src[scan + 1u + k];
                            }
                        } else {
                            memcpy(&dst[out_len], &src[scan + 1u],
                                   (size_t)param_count * sizeof(uint32_t));
                            out_len += param_count;
                        }
                    } else if (phase == 1u && op != D3D9_SHADER_OP_DCL) {
                        if (out_len + total >= dst_capacity) {
                            return false;
                        }
                        memcpy(&dst[out_len], &src[scan],
                               (size_t)total * sizeof(uint32_t));
                        out_len += total;
                    }
                    scan += total;
                }
            }

            pos = preamble_end;
        }
    }
    while (pos < end_pos) {
        uint32_t inst = src[pos];
        uint32_t op = inst & 0xFFFFu;
        uint32_t param_count;
        uint32_t k;
        bool dst_is_scalar_rastout = false;

        if (op == D3D9_SHADER_OP_COMMENT) {
            uint32_t comment_dwords = (inst >> 16) & 0x7FFFu;
            uint32_t total = 1u + comment_dwords;

            if (out_len + total >= dst_capacity) {
                return false;
            }
            memcpy(&dst[out_len], &src[pos], (size_t)total * sizeof(uint32_t));
            out_len += total;
            pos += total;
            continue;
        }

        param_count = vmsvga3d_d3d9_shader_inst_params(src, end_pos, pos,
                                                       major, inst);
        if (param_count > end_pos - pos - 1u) {
            return false;
        }
        if (out_len + 1u + param_count >= dst_capacity) {
            return false;
        }

        bool rewrite_matrix_src0 = false;
        uint32_t matrix_scratch_reg = D3D9_SHADER_MAX_VS_TEMPS;

        /*
         * Direct3D 8 vs_1_x accepted matrix macros (`m4x4`, `m4x3`, `m3x4`,
         * `m3x3`, `m3x2`) where destination and source0 alias the same temp
         * register (e.g. `m3x3 r3, r3, c5`). Direct3D 9 CreateVertexShader()
         * strictly rejects dst == src0 on matrix macros with D3DERR_INVALIDCALL
         * because the macro expands into sequential dp3/dp4 instructions.
         * Break the alias by copying src0 into a free scratch temp register.
         */
        if (stage == VMSVGA3D_D3D9_SHADER_STAGE_VERTEX && major <= 2u &&
            vmsvga3d_d3d9_shader_op_is_matrix(op) && param_count >= 3u) {
            uint32_t dtok = src[pos + 1u];
            uint32_t s0tok = src[pos + 2u];
            uint32_t s1tok = src[pos + 3u];
            uint32_t dtype = vmsvga3d_d3d9_shader_reg_type(dtok);
            uint32_t s0type = vmsvga3d_d3d9_shader_reg_type(s0tok);
            uint32_t dnum = dtok & 0x7FFu;
            uint32_t s0num = s0tok & 0x7FFu;

            if (dtype == D3D9_SHADER_REG_TEMP &&
                s0type == D3D9_SHADER_REG_TEMP &&
                dnum == s0num && dnum < D3D9_SHADER_MAX_VS_TEMPS) {
                matrix_scratch_reg = vmsvga3d_d3d9_shader_pick_matrix_scratch(
                    src, end_pos, pos + 1u + param_count, major,
                    used_temps_mask, dnum, s1tok, op);
                if (matrix_scratch_reg < D3D9_SHADER_MAX_VS_TEMPS) {
                    uint32_t copy_mask = (op == D3D9_SHADER_OP_M4X4 ||
                                          op == D3D9_SHADER_OP_M4X3)
                                             ? D3D9_SHADER_WRITEMASK_ALL
                                             : D3D9_SHADER_WRITEMASK_XYZ;
                    if (out_len + 3u + 1u + param_count >= dst_capacity) {
                        return false;
                    }
                    dst[out_len++] = (major >= 2u)
                                         ? (D3D9_SHADER_OP_MOV | (2u << 24))
                                         : D3D9_SHADER_OP_MOV;
                    uint32_t s0_copy = s0tok;
                    if ((s0_copy & D3D9_SHADER_SWIZZLE_MASK) == 0u) {
                        s0_copy |= D3D9_SHADER_SWIZZLE_NONE <<
                                   D3D9_SHADER_SWIZZLE_SHIFT;
                    }
                    dst[out_len++] = D3D9_SHADER_PARAM_BIT |
                                     (D3D9_SHADER_REG_TEMP << 28) |
                                     copy_mask | matrix_scratch_reg;
                    dst[out_len++] = s0_copy;
                    rewrite_matrix_src0 = true;
                }
            }
        }

        /* D3D9 SM 1.x requires instruction length bits [27:24] to be zero. */
        if (major == 1u) {
            inst &= ~D3D9_SHADER_INST_SIZE_MASK;
        }
        dst[out_len++] = inst;

        if (op == D3D9_SHADER_OP_DEF || op == D3D9_SHADER_OP_DEFI ||
            op == D3D9_SHADER_OP_DEFB) {
            memcpy(&dst[out_len], &src[pos + 1u],
                   (size_t)param_count * sizeof(uint32_t));
            out_len += param_count;
            pos += 1u + param_count;
            continue;
        }

        if (op == D3D9_SHADER_OP_DCL && param_count >= 2u) {
            uint32_t semantic = src[pos + 1u] | D3D9_SHADER_PARAM_BIT;
            uint32_t dest = src[pos + 2u] | D3D9_SHADER_PARAM_BIT;
            uint32_t reg_type = vmsvga3d_d3d9_shader_reg_type(dest);

            if (stage == VMSVGA3D_D3D9_SHADER_STAGE_VERTEX && major == 1u &&
                reg_type == D3D9_SHADER_REG_INPUT &&
                (dest & D3D9_SHADER_WRITEMASK_MASK) == 0u) {
                dest |= D3D9_SHADER_WRITEMASK_ALL;
            } else if (stage == VMSVGA3D_D3D9_SHADER_STAGE_PIXEL &&
                       reg_type == D3D9_SHADER_REG_SAMPLER &&
                       ((semantic >> 27) & 0xFu) ==
                           D3D9_SHADER_SAMP_2D_SHADOW) {
                semantic = (semantic & ~(0xFu << 27)) |
                           (D3D9_SHADER_SAMP_2D << 27);
            }
            if (stage == VMSVGA3D_D3D9_SHADER_STAGE_PIXEL && major >= 2u) {
                dest &= ~D3D9_SHADER_DSTMOD_PARTIALPRECISION;
            }

            dst[out_len++] = semantic;
            dst[out_len++] = dest;
            for (k = 2u; k < param_count; k++) {
                dst[out_len++] = src[pos + 1u + k];
            }
            pos += 1u + param_count;
            continue;
        }

        for (k = 0; k < param_count; k++) {
            uint32_t tok = src[pos + 1u + k];

            if (stage == VMSVGA3D_D3D9_SHADER_STAGE_VERTEX && major <= 2u) {
                uint32_t reg_type = vmsvga3d_d3d9_shader_reg_type(tok);
                uint32_t reg_num = tok & 0x7FFu;

                if (k == 0u) {
                    if (major == 1u && reg_type == D3D9_SHADER_REG_ADDR) {
                        uint32_t mask = tok & D3D9_SHADER_WRITEMASK_MASK;
                        if (mask == 0u || mask == D3D9_SHADER_WRITEMASK_ALL) {
                            tok = (tok & ~D3D9_SHADER_WRITEMASK_MASK) |
                                  D3D9_SHADER_WRITEMASK_X;
                        }
                    } else if (reg_type == D3D9_SHADER_REG_RASTOUT &&
                               (reg_num == D3D9_SHADER_RASTOUT_FOG ||
                                reg_num == D3D9_SHADER_RASTOUT_PTS)) {
                        /*
                         * D3D8 vs_1_x wrote scalar oFog.x / oPts.x with
                         * WRITEMASK_X (0x1), whereas D3D9 rejects explicit
                         * write masks on oFog / oPts and requires
                         * WRITEMASK_ALL (0xF).
                         */
                        dst_is_scalar_rastout = true;
                        if ((tok & D3D9_SHADER_WRITEMASK_MASK) !=
                            D3D9_SHADER_WRITEMASK_ALL) {
                            tok = (tok & ~D3D9_SHADER_WRITEMASK_MASK) |
                                  D3D9_SHADER_WRITEMASK_ALL;
                        }
                    } else if (op == D3D9_SHADER_OP_M4X3 ||
                               op == D3D9_SHADER_OP_M3X3) {
                        /*
                         * D3D8 vs_1_x assemblers commonly emitted matrix ops
                         * m4x3 / m3x3 with the default WRITEMASK_ALL (.xyzw),
                         * whereas D3D9's validator requires exact .xyz (0x7).
                         * Neither op writes .w, so narrowing .xyzw -> .xyz is
                         * semantically lossless.
                         */
                        uint32_t mask = tok & D3D9_SHADER_WRITEMASK_MASK;
                        if (mask == 0u || mask == D3D9_SHADER_WRITEMASK_ALL) {
                            tok = (tok & ~D3D9_SHADER_WRITEMASK_MASK) |
                                  D3D9_SHADER_WRITEMASK_XYZ;
                        }
                    } else if (op == D3D9_SHADER_OP_M3X2) {
                        /*
                         * Similarly, D3D9 requires exact .xy (0x3) for m3x2.
                         */
                        uint32_t mask = tok & D3D9_SHADER_WRITEMASK_MASK;
                        if (mask == 0u || mask == D3D9_SHADER_WRITEMASK_ALL ||
                            mask == D3D9_SHADER_WRITEMASK_XYZ) {
                            tok = (tok & ~D3D9_SHADER_WRITEMASK_MASK) |
                                  D3D9_SHADER_WRITEMASK_XY;
                        }
                    } else if (op == D3D9_SHADER_OP_M4X4 ||
                               op == D3D9_SHADER_OP_M3X4) {
                        uint32_t mask = tok & D3D9_SHADER_WRITEMASK_MASK;
                        if (mask == 0u) {
                            tok = (tok & ~D3D9_SHADER_WRITEMASK_MASK) |
                                  D3D9_SHADER_WRITEMASK_ALL;
                        }
                    }
                } else if (k == 1u && rewrite_matrix_src0) {
                    tok = D3D9_SHADER_PARAM_BIT |
                          (D3D9_SHADER_REG_TEMP << 28) |
                          (D3D9_SHADER_SWIZZLE_NONE <<
                           D3D9_SHADER_SWIZZLE_SHIFT) |
                          matrix_scratch_reg;
                } else if (reg_type != D3D9_SHADER_REG_ADDR) {
                    uint32_t swiz = (tok & D3D9_SHADER_SWIZZLE_MASK) >>
                                    D3D9_SHADER_SWIZZLE_SHIFT;

                    if (major == 1u && k == 1u &&
                        vmsvga3d_d3d9_shader_op_is_scalar_src(op) &&
                        swiz == D3D9_SHADER_SWIZZLE_NONE) {
                        /*
                         * D3D8 scalar ops (rcp/rsq/exp/expp/log/logp) with
                         * default .xyzw swizzle read .w; D3D9 requires an
                         * explicit replicate swizzle.
                         */
                        tok = (tok & ~D3D9_SHADER_SWIZZLE_MASK) |
                              (D3D9_SHADER_SWIZZLE_WWWW <<
                               D3D9_SHADER_SWIZZLE_SHIFT);
                    } else if (dst_is_scalar_rastout &&
                               vmsvga3d_d3d9_shader_op_is_componentwise(op) &&
                               !vmsvga3d_d3d9_shader_swizzle_is_replicate(
                                   swiz)) {
                        uint32_t lane0 = swiz & 0x3u;
                        uint32_t rep = lane0 | (lane0 << 2) | (lane0 << 4) |
                                       (lane0 << 6);
                        tok = (tok & ~D3D9_SHADER_SWIZZLE_MASK) |
                              (rep << D3D9_SHADER_SWIZZLE_SHIFT);
                    }
                }

                dst[out_len++] = tok;

                /*
                 * In vs_1_1, relative addressing (relAddr=1) implicitly uses
                 * a0.x with no follow-up address token.  Strip any SM2-style
                 * trailing SVGA3DREG_ADDR token if present.
                 */
                if (major == 1u && k >= 1u &&
                    (tok & D3D9_SHADER_RELADDR_BIT) != 0u &&
                    k + 1u < param_count &&
                    vmsvga3d_d3d9_shader_reg_type(src[pos + 1u + k + 1u]) ==
                        D3D9_SHADER_REG_ADDR) {
                    k++;
                }
            } else if (stage == VMSVGA3D_D3D9_SHADER_STAGE_PIXEL &&
                       major >= 2u && k == 0u &&
                       (vmsvga3d_d3d9_shader_reg_type(tok) ==
                            D3D9_SHADER_REG_COLOROUT ||
                        vmsvga3d_d3d9_shader_reg_type(tok) ==
                            D3D9_SHADER_REG_TEMP) &&
                       (tok & D3D9_SHADER_DSTMOD_PARTIALPRECISION) != 0u) {
                /*
                 * D3D9 SM 2.0+ forbids destination modifiers (including _pp)
                 * on output color registers oC#, and some validators/drivers
                 * also reject _pp on pixel shader temps and declarations.
                 * _pp is an ignorable precision hint, so stripping it
                 * preserves exact semantics.
                 */
                dst[out_len++] = tok & ~D3D9_SHADER_DSTMOD_PARTIALPRECISION;
            } else {
                dst[out_len++] = tok;
            }
        }

        pos += 1u + param_count;
    }

    if (out_len >= dst_capacity) {
        return false;
    }
    dst[out_len++] = D3D9_SHADER_OP_END;
    *out_dwords = out_len;

    if (out_len == src_dwords &&
        memcmp(dst, src, (size_t)out_len * sizeof(uint32_t)) == 0) {
        return false;
    }

    return true;
}

bool vmsvga3d_d3d9_inspect_texture_mip0(SVGA3dSurfaceFormat format,
                                        uint32_t width, uint32_t height,
                                        uint32_t pitch, const uint8_t *data,
                                        size_t data_size,
                                        VMSVGA3DD3D9TextureMip0Stats *out)
{
    uint32_t bpp = 0u;
    uint32_t min_pitch;
    uint32_t row_pitch;
    uint32_t rows;
    uint32_t step_x = 1u;
    uint32_t step_y = 1u;
    uint32_t y;
    uint32_t x;
    uint64_t total_px;

    if (out == NULL) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    out->width = width;
    out->height = height;

    if (data == NULL || width == 0u || height == 0u || data_size == 0u) {
        return false;
    }

    switch (format) {
    case SVGA3D_A8R8G8B8:
    case SVGA3D_X8R8G8B8:
        bpp = 4u;
        break;
    case SVGA3D_A1R5G5B5:
    case SVGA3D_X1R5G5B5:
    case SVGA3D_A4R4G4B4:
    case SVGA3D_R5G6B5:
    case SVGA3D_LUMINANCE8_ALPHA8:
        bpp = 2u;
        break;
    case SVGA3D_LUMINANCE8:
    case SVGA3D_P8:
        bpp = 1u;
        break;
    default:
        return false;
    }

    if (width > UINT32_MAX / bpp) {
        return false;
    }
    min_pitch = width * bpp;
    row_pitch = (pitch >= min_pitch) ? pitch : min_pitch;
    rows = (uint32_t)(data_size / row_pitch);
    if (rows == 0u) {
        return false;
    }
    if (rows > height) {
        rows = height;
    }

    total_px = (uint64_t)width * (uint64_t)rows;
    while (total_px / ((uint64_t)step_x * (uint64_t)step_y) > 262144u) {
        if (step_y <= step_x && step_y < rows) {
            step_y *= 2u;
        } else if (step_x < width) {
            step_x *= 2u;
        } else {
            break;
        }
    }

    out->supported = true;
    out->min_alpha = 255u;
    out->max_alpha = 0u;

    for (y = 0u; y < rows; y += step_y) {
        const uint8_t *row = data + (size_t)y * (size_t)row_pitch;

        for (x = 0u; x < width; x += step_x) {
            uint32_t raw = 0u;
            uint32_t rgb = 0u;
            uint8_t alpha = 255u;

            if (bpp == 4u) {
                memcpy(&raw, row + (size_t)x * 4u, 4u);
                rgb = raw & 0x00FFFFFFu;
                alpha = (format == SVGA3D_A8R8G8B8)
                            ? (uint8_t)((raw >> 24) & 0xFFu)
                            : 255u;
            } else if (bpp == 2u) {
                uint16_t raw16 = 0u;
                memcpy(&raw16, row + (size_t)x * 2u, 2u);
                raw = raw16;
                switch (format) {
                case SVGA3D_A1R5G5B5:
                    rgb = raw16 & 0x7FFFu;
                    alpha = (raw16 & 0x8000u) ? 255u : 0u;
                    break;
                case SVGA3D_X1R5G5B5:
                    rgb = raw16 & 0x7FFFu;
                    alpha = 255u;
                    break;
                case SVGA3D_A4R4G4B4: {
                    uint8_t a4 = (uint8_t)((raw16 >> 12) & 0xFu);
                    rgb = raw16 & 0x0FFFu;
                    alpha = (uint8_t)((a4 << 4) | a4);
                    break;
                }
                case SVGA3D_R5G6B5:
                    rgb = raw16;
                    alpha = 255u;
                    break;
                case SVGA3D_LUMINANCE8_ALPHA8:
                    rgb = raw16 & 0xFFu;
                    alpha = (uint8_t)((raw16 >> 8) & 0xFFu);
                    break;
                default:
                    break;
                }
            } else {
                raw = row[x];
                rgb = raw;
                alpha = 255u;
            }

            if (out->sampled_pixels == 0u) {
                out->sample_first = raw;
            }
            out->sample_last = raw;
            out->sampled_pixels++;
            if (rgb != 0u) {
                out->nonzero_rgb_pixels++;
            }
            if (alpha != 0u) {
                out->nonzero_alpha_pixels++;
            }
            if (alpha == 255u) {
                out->full_alpha_pixels++;
            }
            if (alpha < out->min_alpha) {
                out->min_alpha = alpha;
            }
            if (alpha > out->max_alpha) {
                out->max_alpha = alpha;
            }
        }
    }

    {
        uint32_t mid_y = rows / 2u;
        uint32_t mid_x = width / 2u;
        const uint8_t *mid_ptr =
            data + (size_t)mid_y * (size_t)row_pitch + (size_t)mid_x * bpp;

        if (bpp == 4u) {
            memcpy(&out->sample_mid, mid_ptr, 4u);
        } else if (bpp == 2u) {
            uint16_t raw16 = 0u;
            memcpy(&raw16, mid_ptr, 2u);
            out->sample_mid = raw16;
        } else {
            out->sample_mid = *mid_ptr;
        }
    }

    return out->sampled_pixels != 0u;
}

bool vmsvga3d_d3d9_sample_draw_vertex(
    const VMSVGA3DD3D9VertexElement *elements, uint32_t element_count,
    const VMSVGA3DD3D9VertexStream *streams, uint32_t stream_count,
    const uint8_t *const *stream_data, const size_t *stream_sizes,
    bool indexed, const uint8_t *index_data, size_t index_size,
    uint32_t index_width, uint32_t start_index, uint32_t index_count,
    int32_t base_vertex_index, uint32_t nonindexed_start_vertex,
    VMSVGA3DD3D9VertexSample *out)
{
    uint32_t elem_limit;
    uint32_t e;

    if (out == NULL) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    out->indexed = indexed;

    if (elements == NULL || element_count == 0u || streams == NULL ||
        stream_count == 0u || stream_data == NULL || stream_sizes == NULL) {
        return false;
    }

    if (indexed) {
        uint64_t first_off;
        uint32_t scan_count;
        uint32_t k;
        uint32_t min_idx = UINT32_MAX;
        uint32_t max_idx = 0u;

        if (index_data == NULL ||
            (index_width != sizeof(uint16_t) &&
             index_width != sizeof(uint32_t)) ||
            index_count == 0u) {
            return false;
        }
        first_off = (uint64_t)start_index * (uint64_t)index_width;
        if (first_off >= index_size || index_width > index_size - first_off) {
            return false;
        }

        {
            uint64_t avail_indices = (index_size - first_off) / index_width;
            scan_count = index_count;
            if ((uint64_t)scan_count > avail_indices) {
                scan_count = (uint32_t)avail_indices;
            }
            if (scan_count > 65536u) {
                scan_count = 65536u;
            }
        }

        for (k = 0u; k < scan_count; k++) {
            const uint8_t *ip =
                index_data + (size_t)(first_off + (uint64_t)k * index_width);
            uint32_t idx;

            if (index_width == sizeof(uint16_t)) {
                uint16_t idx16 = 0u;
                memcpy(&idx16, ip, sizeof(idx16));
                idx = idx16;
            } else {
                memcpy(&idx, ip, sizeof(idx));
            }
            if (k == 0u) {
                out->raw_index = idx;
            }
            if (idx < min_idx) {
                min_idx = idx;
            }
            if (idx > max_idx) {
                max_idx = idx;
            }
        }

        out->scanned_min_idx = min_idx;
        out->scanned_max_idx = max_idx;
        out->index_bounds_valid = scan_count != 0u;
        out->vertex_index =
            (int64_t)base_vertex_index + (int64_t)out->raw_index;
    } else {
        out->raw_index = nonindexed_start_vertex;
        out->vertex_index = (int64_t)nonindexed_start_vertex;
    }

    elem_limit = element_count;
    if (elem_limit > VMSVGA3D_D3D9_VERTEX_SAMPLE_MAX_ELEMS) {
        elem_limit = VMSVGA3D_D3D9_VERTEX_SAMPLE_MAX_ELEMS;
    }
    out->elem_count = elem_limit;

    for (e = 0u; e < elem_limit; e++) {
        const VMSVGA3DD3D9VertexElement *el = &elements[e];
        uint32_t elem_size;
        uint64_t byte_off;
        const uint8_t *ptr;
        uint32_t st = el->stream;

        out->elem_type[e] = el->type;
        out->elem_usage[e] = el->usage;
        out->elem_usage_index[e] = el->usage_index;

        if (out->vertex_index < 0 || st >= stream_count ||
            stream_data[st] == NULL) {
            continue;
        }
        elem_size = vmsvga3d_d3d9_decl_type_size(el->type);
        if (elem_size == 0u) {
            continue;
        }
        if (streams[st].stride != 0u &&
            (uint64_t)out->vertex_index >
                (UINT64_MAX - streams[st].source_offset - el->offset) /
                    streams[st].stride) {
            continue;
        }
        byte_off = (uint64_t)streams[st].source_offset +
                   (uint64_t)out->vertex_index * (uint64_t)streams[st].stride +
                   (uint64_t)el->offset;
        if (byte_off > stream_sizes[st] ||
            elem_size > stream_sizes[st] - byte_off) {
            continue;
        }

        ptr = stream_data[st] + (size_t)byte_off;
        switch (el->type) {
        case 0: /* FLOAT1 */
        case 1: /* FLOAT2 */
        case 2: /* FLOAT3 */
        case 3: /* FLOAT4 */
            memcpy(out->elem_f[e], ptr, (size_t)(el->type + 1u) * sizeof(float));
            memcpy(&out->elem_u32[e], ptr, sizeof(uint32_t));
            out->elem_ok[e] = true;
            break;
        case 4: /* D3DCOLOR (BGRA byte order in memory -> R,G,B,A floats) */
            memcpy(&out->elem_u32[e], ptr, sizeof(uint32_t));
            out->elem_f[e][0] = (float)ptr[2] / 255.0f;
            out->elem_f[e][1] = (float)ptr[1] / 255.0f;
            out->elem_f[e][2] = (float)ptr[0] / 255.0f;
            out->elem_f[e][3] = (float)ptr[3] / 255.0f;
            out->elem_ok[e] = true;
            break;
        case 5: /* UBYTE4 */
            memcpy(&out->elem_u32[e], ptr, sizeof(uint32_t));
            out->elem_f[e][0] = (float)ptr[0];
            out->elem_f[e][1] = (float)ptr[1];
            out->elem_f[e][2] = (float)ptr[2];
            out->elem_f[e][3] = (float)ptr[3];
            out->elem_ok[e] = true;
            break;
        case 8: /* UBYTE4N */
            memcpy(&out->elem_u32[e], ptr, sizeof(uint32_t));
            out->elem_f[e][0] = (float)ptr[0] / 255.0f;
            out->elem_f[e][1] = (float)ptr[1] / 255.0f;
            out->elem_f[e][2] = (float)ptr[2] / 255.0f;
            out->elem_f[e][3] = (float)ptr[3] / 255.0f;
            out->elem_ok[e] = true;
            break;
        case 6: /* SHORT2 */
        case 7: /* SHORT4 */ {
            int16_t sv[4] = { 0 };
            uint32_t nc = (el->type == 6) ? 2u : 4u;
            uint32_t c;
            memcpy(sv, ptr, (size_t)nc * sizeof(int16_t));
            for (c = 0u; c < nc; c++) {
                out->elem_f[e][c] = (float)sv[c];
            }
            memcpy(&out->elem_u32[e], ptr, sizeof(uint32_t));
            out->elem_ok[e] = true;
            break;
        }
        default:
            if (elem_size >= sizeof(uint32_t)) {
                memcpy(&out->elem_u32[e], ptr, sizeof(uint32_t));
                out->elem_ok[e] = true;
            }
            break;
        }
    }

    out->valid = true;
    return true;
}

bool vmsvga3d_d3d9_format_is_depth_stencil(SVGA3dSurfaceFormat format)
{
    switch (format) {
    case SVGA3D_Z_D32:
    case SVGA3D_Z_D16:
    case SVGA3D_Z_D24S8:
    case SVGA3D_Z_D15S1:
    case SVGA3D_Z_D24X8:
    case SVGA3D_Z_DF16:
    case SVGA3D_Z_DF24:
    case SVGA3D_Z_D24S8_INT:
    case SVGA3D_R32G8X24_TYPELESS:
    case SVGA3D_D32_FLOAT_S8X24_UINT:
    case SVGA3D_X32_G8X24_UINT:
    case SVGA3D_D32_FLOAT:
    case SVGA3D_R24G8_TYPELESS:
    case SVGA3D_D24_UNORM_S8_UINT:
    case SVGA3D_X24_G8_UINT:
    case SVGA3D_D16_UNORM:
        return true;
    default:
        return false;
    }
}

bool vmsvga3d_d3d9_mob_color_coherence_eligible(
    bool guest_backed, SVGA3dSurfaceFormat format,
    SVGA3dSurfaceAllFlags surface_flags, uint32_t multisample_count,
    bool d3d11_resident)
{
    return guest_backed &&
           format != SVGA3D_BUFFER &&
           multisample_count <= 1u &&
           !d3d11_resident &&
           (surface_flags & SVGA3D_SURFACE_VOLUME) == 0 &&
           (surface_flags & SVGA3D_SURFACE_HINT_DEPTHSTENCIL) == 0 &&
           (surface_flags & SVGA3D_SURFACE_BIND_DEPTH_STENCIL) == 0 &&
           !vmsvga3d_d3d9_format_is_depth_stencil(format);
}

void vmsvga3d_d3d9_mob_stale_mark_subresource(
    uint64_t *stale_mask, bool guest_backed, SVGA3dSurfaceFormat format,
    SVGA3dSurfaceAllFlags surface_flags, uint32_t multisample_count,
    bool d3d11_resident, uint32_t subresource, uint32_t mip_count)
{
    if (stale_mask == NULL || subresource >= 64u || subresource >= mip_count) {
        return;
    }

    if (!vmsvga3d_d3d9_mob_color_coherence_eligible(
            guest_backed, format, surface_flags, multisample_count,
            d3d11_resident)) {
        return;
    }

    *stale_mask |= (UINT64_C(1) << subresource);
}

void vmsvga3d_d3d9_mob_stale_clear_subresource(
    uint64_t *stale_mask, uint32_t subresource)
{
    if (stale_mask == NULL || subresource >= 64u) {
        return;
    }

    *stale_mask &= ~(UINT64_C(1) << subresource);
}

void vmsvga3d_d3d9_mob_stale_on_gb_update(
    uint64_t *stale_mask, uint32_t subresource, bool full_image_update)
{
    if (!full_image_update) {
        return;
    }

    vmsvga3d_d3d9_mob_stale_clear_subresource(stale_mask, subresource);
}

void vmsvga3d_d3d9_mob_stale_on_gb_bind(
    uint64_t *stale_mask, uint32_t old_mobid, uint32_t new_mobid)
{
    if (stale_mask == NULL || old_mobid == new_mobid) {
        return;
    }

    *stale_mask = 0;
}

uint64_t vmsvga3d_d3d9_mob_invalidate_flush_mask(
    uint64_t stale_mask, bool guest_backed, SVGA3dSurfaceFormat format,
    SVGA3dSurfaceAllFlags surface_flags, uint32_t multisample_count,
    bool d3d11_resident, uint32_t mip_count, bool entire_surface,
    uint32_t subresource)
{
    uint32_t tracked_count;
    uint64_t valid_mask;

    if (stale_mask == 0 || mip_count == 0 ||
        !vmsvga3d_d3d9_mob_color_coherence_eligible(
            guest_backed, format, surface_flags, multisample_count,
            d3d11_resident)) {
        return 0;
    }

    tracked_count = mip_count < 64u ? mip_count : 64u;
    valid_mask = tracked_count == 64u
                     ? UINT64_MAX
                     : ((UINT64_C(1) << tracked_count) - 1u);

    if (entire_surface) {
        return stale_mask & valid_mask;
    }

    if (subresource >= tracked_count) {
        return 0;
    }

    return stale_mask & (UINT64_C(1) << subresource);
}

bool vmsvga3d_d3d9_gb_update_needs_preserve(
    uint64_t stale_mask, bool guest_backed, SVGA3dSurfaceFormat format,
    SVGA3dSurfaceAllFlags surface_flags, uint32_t multisample_count,
    bool d3d11_resident, uint32_t mip_count, uint32_t subresource,
    bool full_image_update)
{
    if (full_image_update) {
        return false;
    }

    if (!vmsvga3d_d3d9_mob_color_coherence_eligible(
            guest_backed, format, surface_flags, multisample_count,
            d3d11_resident) ||
        subresource >= 64u || subresource >= mip_count) {
        return true;
    }

    return (stale_mask & (UINT64_C(1) << subresource)) != 0u;
}

bool vmsvga3d_surface_is_implicit_volume(
    SVGA3dSurfaceAllFlags surface_flags, SVGA3dSurfaceFormat format,
    uint32_t depth, uint32_t array_elements)
{
    return format != SVGA3D_BUFFER &&
           depth > 1 &&
           array_elements == 1 &&
           (surface_flags & (SVGA3D_SURFACE_1D |
                             SVGA3D_SURFACE_CUBEMAP |
                             SVGA3D_SURFACE_ARRAY |
                             SVGA3D_SURFACE_SCREENTARGET)) == 0;
}

SVGA3dSurfaceAllFlags vmsvga3d_surface_normalize_volume_flags(
    SVGA3dSurfaceAllFlags surface_flags, SVGA3dSurfaceFormat format,
    uint32_t depth, uint32_t array_elements)
{
    if (vmsvga3d_surface_is_implicit_volume(surface_flags, format, depth,
                                           array_elements)) {
        return surface_flags | SVGA3D_SURFACE_VOLUME;
    }

    return surface_flags;
}

bool vmsvga3d_surface_base_size_valid(
    SVGA3dSurfaceAllFlags surface_flags, SVGA3dSurfaceFormat format,
    uint32_t width, uint32_t height, uint32_t depth, uint32_t array_elements)
{
    if (width == 0 || height == 0 || depth == 0) {
        return false;
    }

    if (format == SVGA3D_BUFFER) {
        return true;
    }

    if ((surface_flags & SVGA3D_SURFACE_VOLUME) != 0 ||
        vmsvga3d_surface_is_implicit_volume(surface_flags, format, depth,
                                            array_elements)) {
        if ((surface_flags & (SVGA3D_SURFACE_1D |
                              SVGA3D_SURFACE_CUBEMAP |
                              SVGA3D_SURFACE_ARRAY |
                              SVGA3D_SURFACE_SCREENTARGET)) != 0 ||
            array_elements != 1) {
            return false;
        }
        return width <= 2048 && height <= 2048 && depth <= 2048;
    }

    if ((surface_flags & SVGA3D_SURFACE_1D) != 0) {
        return width <= 16384 && height == 1 && depth == 1;
    }

    return width <= 16384 && height <= 16384 && depth == 1;
}

bool vmsvga3d_d3d9_upload_requires_dirty_mark(
    VMSVGA3DD3D9HostResourceType resource_type, uint32_t d3d9_levels,
    uint32_t level, uint32_t *out_face, uint32_t *out_mip)
{
    if (d3d9_levels == 0) {
        return false;
    }

    if (resource_type == VMSVGA3D_D3D9_HOST_RESOURCE_CUBE_TEXTURE) {
        uint32_t face = level / d3d9_levels;
        uint32_t mip = level % d3d9_levels;

        if (face >= SVGA3D_MAX_SURFACE_FACES) {
            return false;
        }
        if (out_face != NULL) {
            *out_face = face;
        }
        if (out_mip != NULL) {
            *out_mip = mip;
        }
        return mip > 0;
    }

    if (resource_type == VMSVGA3D_D3D9_HOST_RESOURCE_VOLUME_TEXTURE) {
        if (level >= d3d9_levels) {
            return false;
        }
        if (out_face != NULL) {
            *out_face = 0;
        }
        if (out_mip != NULL) {
            *out_mip = level;
        }
        return level > 0;
    }

    return false;
}


#ifdef VMSVGA3D_D3D9_RUNTIME_INTEGRATION

/*
 * VGPU9 execution boundary.  The protocol/FIFO layer owns command parsing and
 * CPU fallback; D3D9-specific host realization stays here and talks to the
 * shared renderer through vmware_vga_dxvk.c.
 */

bool vmsvga3d_d3d9_runtime_surface_info(
    struct vmsvga_state_s *s, struct vmsvga3d_surface_s *surface,
    VMSVGA3DD3D9TransferSurface *info)
{
    const struct svga3d_surface_desc *desc;

    if (surface == NULL || info == NULL) {
        return false;
    }

    desc = svga3dsurface_get_desc(surface->format);
    if (desc->format != surface->format || desc->bytes_per_block == 0 ||
        desc->block_size.width == 0 || desc->block_size.height == 0 ||
        desc->block_size.depth == 0) {
        return false;
    }

    memset(info, 0, sizeof(*info));
    info->surface_flags =
        vmsvga3d_d3d9_normalize_surface_flags(surface->surface_flags,
                                               surface->format);

    info->block_width = desc->block_size.width;
    info->block_height = desc->block_size.height;
    info->block_depth = desc->block_size.depth;
    info->bytes_per_block = desc->bytes_per_block;
    (void)s;

    return vmsvga3d_dxvk_surface_info(surface->dxvk_surface, info);
}

static bool vmsvga3d_d3d9_transfer_surface_info(
    struct vmsvga_state_s *s, VMSVGA3DSurface *surface,
    VMSVGA3DD3D9TransferSurface *info)
{
    return vmsvga3d_d3d9_runtime_surface_info(s, surface, info);
}


static bool vmsvga3d_dxvk_resource_plan(
    struct vmsvga_state_s *s, VMSVGA3DSurface *surface,
    VMSVGA3DD3D9ResourceUse use, bool allow_native,
    VMSVGA3DD3D9ResourcePlan *plan)
{
    VMSVGA3DD3D9SurfaceInfo info = { 0 };
    VMSVGA3DD3D9ResourceCaps caps = { 0 };

    if (s == NULL || surface == NULL || plan == NULL ||
        surface->mip_count == 0 || surface->mips == NULL ||
        surface->face[0].numMipLevels == 0 ||
        surface->storage_bytes > UINT32_MAX) {
        return false;
    }

    /* Both video representations support a single 2D image.  Do not
     * route cube, volume, mipmapped or multisampled YUV through this path. */
    if (vmsvga3d_video_yuv(surface->format) &&
        (surface->mip_count != 1 || surface->array_elements != 1 ||
         surface->mips[0].size.depth != 1 ||
         (surface->mips[0].size.width & 1u) != 0 ||
         (vmsvga3d_video_planar(surface->format) &&
          (surface->mips[0].size.height & 1u) != 0) ||
         surface->multisample_count > 1 ||
         (surface->surface_flags & (SVGA3D_SURFACE_CUBEMAP |
          SVGA3D_SURFACE_VOLUME | SVGA3D_SURFACE_AUTOGENMIPMAPS)) != 0)) {
        return false;
    }

    /* Native D3D9 has no texture-array resource type.  A cube texture is one
     * six-face cube whose LevelCount is the per-face mip count, not VMware's
     * flattened face x mip subresource count. */
    if ((surface->surface_flags & SVGA3D_SURFACE_CUBEMAP) != 0) {
        if (surface->array_elements != SVGA3D_MAX_SURFACE_FACES ||
            surface->mips[0].size.width != surface->mips[0].size.height ||
            surface->mips[0].size.depth != 1) {
            return false;
        }
    } else if (surface->array_elements != 1) {
        return false;
    }

    info.surface_flags = surface->surface_flags;
    info.format = (surface->d3d9_swapchain_alpha_promoted &&
                   surface->format == SVGA3D_X8R8G8B8)
                      ? SVGA3D_A8R8G8B8
                      : surface->format;
    info.size = surface->mips[0].size;
    info.mip_levels = surface->face[0].numMipLevels;
    info.multisample_count = surface->multisample_count;
    info.autogen_filter = surface->autogen_filter;
    info.surface_bytes = (uint32_t)surface->storage_bytes;
    if (allow_native && vmsvga3d_video_yuv(surface->format) &&
        use == VMSVGA3D_D3D9_RESOURCE_USE_TEXTURE &&
        (surface->surface_flags & (SVGA3D_SURFACE_HINT_RENDERTARGET |
         SVGA3D_SURFACE_HINT_DEPTHSTENCIL)) == 0 &&
        vmsvga3d_dxvk_d3d9_supports_video(
            s->dxvk, vmsvga3d_d3d9_surface_format(surface->format))) {
        memset(plan, 0, sizeof(*plan));
        plan->use = use;
        plan->normalized_surface_flags = vmsvga3d_d3d9_normalize_surface_flags(
            surface->surface_flags, surface->format);
        plan->post_surface_flags = plan->normalized_surface_flags;
        plan->requested_format = vmsvga3d_d3d9_surface_format(surface->format);
        plan->actual_format = plan->requested_format;
        /* Native video is input-only; do not request speculative render-target
         * usage or dynamic usage on either side of the full-image upload. */
        vmsvga3d_d3d9_create_desc(&plan->primary, D3D9_RTYPE_TEXTURE, &info,
                                  1, 0, plan->actual_format, D3D9_POOL_DEFAULT);
        plan->bounce = plan->primary;
        plan->bounce.pool = D3D9_POOL_SYSTEMMEM;
        plan->has_bounce = true;
        return true;
    }

    /* Prefer native A8B8G8R8 storage when supported; otherwise use the
     * channel-swap conversion at the CPU/native transfer boundary. */
    /* GPU-written video surfaces and unsupported native formats use the
     * RGB representation, with CPU conversion at the transfer boundary. */
    caps.supports_uyvy = false;
    caps.supports_yuy2 = false;
    caps.supports_a8b8g8r8 = vmsvga3d_dxvk_d3d9_qualify_format_caps(
        s->dxvk, D3D9_FMT_A8B8G8R8,
        SVGA3DFORMAT_OP_TEXTURE | SVGA3DFORMAT_OP_OFFSCREENPLAIN) != 0;
    caps.supports_intz = vmsvga3d_dxvk_d3d9_supports_intz(s->dxvk);

    if (!vmsvga3d_d3d9_resource_plan(&info, use, &caps, plan)) {
        return false;
    }
    if ((plan->actual_format != plan->requested_format ||
         plan->needs_format_conversion || plan->has_emulated) &&
        (plan->actual_format != D3D9_FMT_A8R8G8B8 ||
         (!vmsvga3d_video_yuv(surface->format) &&
          surface->format != SVGA3D_R8G8B8A8_UNORM))) {
        return false;
    }

    return true;
}

static bool vmsvga3d_dxvk_video_image(
    VMSVGA3DDxvk *dxvk, VMSVGA3DDxvkSurface *dxvk_surface,
    SVGA3dSurfaceFormat format, uint32_t level,
    VMSVGA3DSurfaceImage *image, bool readback)
{
    uint64_t pitch = (uint64_t)image->size.width * 4u;
    uint64_t size = pitch * image->size.height;
    uint8_t *rgb;
    bool success;

    if (image->data == NULL || image->size.depth != 1 || pitch == 0 ||
        pitch > UINT32_MAX || size == 0 || size > UINT32_MAX) {
        return false;
    }
    rgb = g_try_malloc((size_t)size);
    if (rgb == NULL) {
        return false;
    }
    if (readback) {
        success = vmsvga3d_dxvk_surface_readback_level(
            dxvk, dxvk_surface, level, rgb, (uint32_t)pitch, image->size.height);
        if (success) {
            success = vmsvga3d_video_from_bgra(
                format, image->size.width, image->size.height,
                rgb, (uint32_t)pitch, (uint32_t)size, image->data,
                image->pitch, image->data_size);
        }
    } else {
        success = vmsvga3d_video_to_bgra(
            format, image->size.width, image->size.height, image->data,
            image->pitch, image->data_size, rgb, (uint32_t)pitch, (uint32_t)size);
        if (success) {
            success = vmsvga3d_dxvk_surface_upload_level(
                dxvk, dxvk_surface, level, rgb, (uint32_t)pitch,
                image->size.height, 1, (uint32_t)size);
        }
    }
    g_free(rgb);
    return success;
}

static bool vmsvga3d_dxvk_upload_image(VMSVGA3DDxvk *dxvk,
                                        VMSVGA3DDxvkSurface *dxvk_surface,
                                        SVGA3dSurfaceFormat format,
                                        uint32_t level,
                                        VMSVGA3DSurfaceImage *image)
{
    VMSVGA3DD3D9TransferSurface info = { 0 };
    uint32_t planes;
    uint32_t rows;

    if (image == NULL ||
        !vmsvga3d_dxvk_surface_info(dxvk_surface, &info)) {
        return false;
    }
    if (vmsvga3d_video_yuv(format) &&
        info.format == vmsvga3d_d3d9_surface_format(format)) {
        return level == 0 && image->size.depth == 1 &&
               vmsvga3d_dxvk_surface_upload_video(
                   dxvk, dxvk_surface, format, image->size.width,
                   image->size.height, image->data, image->pitch,
                   image->data_size);
    }
    if (info.format == D3D9_FMT_A8R8G8B8 &&
        (vmsvga3d_video_yuv(format) || format == SVGA3D_R8G8B8A8_UNORM)) {
        return vmsvga3d_dxvk_video_image(
            dxvk, dxvk_surface, format, level, image, false);
    }

    if (image == NULL || image->data == NULL || image->pitch == 0 ||
        image->plane_size == 0 || image->data_size == 0 ||
        image->plane_size % image->pitch != 0 ||
        image->data_size % image->plane_size != 0) {
        return false;
    }

    rows = image->plane_size / image->pitch;
    planes = image->data_size / image->plane_size;
    if (rows == 0 || planes == 0) {
        return false;
    }

    return vmsvga3d_dxvk_surface_upload_level(
        dxvk, dxvk_surface, level, image->data, image->pitch, rows,
        planes, image->plane_size);
}

static bool vmsvga3d_dxvk_readback_image(
    VMSVGA3DDxvk *dxvk, VMSVGA3DDxvkSurface *dxvk_surface,
    SVGA3dSurfaceFormat format, uint32_t level, VMSVGA3DSurfaceImage *image)
{
    VMSVGA3DD3D9TransferSurface info = { 0 };
    uint32_t rows;

    if (image == NULL ||
        !vmsvga3d_dxvk_surface_info(dxvk_surface, &info)) {
        return false;
    }
    if (vmsvga3d_video_yuv(format) &&
        info.format == vmsvga3d_d3d9_surface_format(format)) {
        VMSVGA3DVideoLayout layout;

        /* Native YUV is input-only.  All writes originate in this shadow;
         * DXVK's format converter has no RGB-to-YUV readback operation. */
        return info.resident && level == 0 && image->data != NULL &&
               image->size.depth == 1 && info.usage == 0 &&
               vmsvga3d_video_layout(format, image->size.width,
                   image->size.height, image->pitch, &layout) &&
               layout.size <= image->data_size;
    }
    if (info.format == D3D9_FMT_A8R8G8B8 &&
        (vmsvga3d_video_yuv(format) || format == SVGA3D_R8G8B8A8_UNORM)) {
        return vmsvga3d_dxvk_video_image(
            dxvk, dxvk_surface, format, level, image, true);
    }

    if (image == NULL || image->data == NULL || image->pitch == 0 ||
        image->plane_size == 0 || image->size.depth != 1 ||
        image->plane_size % image->pitch != 0) {
        return false;
    }

    rows = image->plane_size / image->pitch;

    return vmsvga3d_dxvk_surface_readback_level(
        dxvk, dxvk_surface, level, image->data, image->pitch, rows);
}

VMSVGA3DD3D9AccelResult vmsvga3d_d3d9_runtime_upload_surface_image(
    struct vmsvga_state_s *s, VMSVGA3DSurface *surface,
    VMSVGA3DSurfaceImage *image, uint32_t level, uint32_t offset,
    uint32_t size)
{
    VMSVGA3DD3D9TransferSurface info;

    if (s == NULL || surface == NULL || image == NULL ||
        !vmsvga3d_dxvk_ready(s->dxvk) ||
        !vmsvga3d_d3d9_transfer_surface_info(s, surface, &info) ||
        !info.resident) {
        return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
    }

    if (surface->dxvk_surface == NULL || level >= surface->mip_count ||
        image->data == NULL || offset > image->data_size ||
        size > image->data_size - offset) {
        return VMSVGA3D_D3D9_ACCEL_FAILED;
    }

    if (vmsvga3d_d3d9_transfer_buffer(&info)) {
        if (level != 0 || size == 0) {
            return VMSVGA3D_D3D9_ACCEL_FAILED;
        }

        /*
         * Defer all dynamic buffer range updates until the pre-draw flush.
         * The flush chooses D3DLOCK_DISCARD (full range or post-invalidation),
         * D3DLOCK_NOOVERWRITE (proven disjoint from tracked in-flight draws),
         * small-buffer full-shadow D3DLOCK_DISCARD (<= 64 KiB overlap), or
         * flags=0 (large-buffer overlap / eviction / replacement).
         */
        if (!vmsvga3d_dxvk_surface_defer_buffer_range(
                surface->dxvk_surface, offset, size)) {
            return VMSVGA3D_D3D9_ACCEL_FAILED;
        }
        return VMSVGA3D_D3D9_ACCEL_COMPLETE;
    }

    if (info.resource_type != VMSVGA3D_D3D9_HOST_RESOURCE_TEXTURE &&
        info.resource_type != VMSVGA3D_D3D9_HOST_RESOURCE_CUBE_TEXTURE &&
        info.resource_type != VMSVGA3D_D3D9_HOST_RESOURCE_VOLUME_TEXTURE &&
        info.resource_type != VMSVGA3D_D3D9_HOST_RESOURCE_SURFACE) {
        return VMSVGA3D_D3D9_ACCEL_FAILED;
    }

    if (!vmsvga3d_dxvk_upload_image(s->dxvk, surface->dxvk_surface, surface->format, level,
                                    image)) {
        return VMSVGA3D_D3D9_ACCEL_FAILED;
    }

    return VMSVGA3D_D3D9_ACCEL_COMPLETE;
}

VMSVGA3DD3D9AccelResult vmsvga3d_d3d9_runtime_readback_surface_image(
    struct vmsvga_state_s *s, VMSVGA3DSurface *surface,
    VMSVGA3DSurfaceImage *image, uint32_t level)
{
    VMSVGA3DD3D9TransferSurface info;

    if (s == NULL || surface == NULL || image == NULL ||
        !vmsvga3d_dxvk_ready(s->dxvk) ||
        !vmsvga3d_d3d9_transfer_surface_info(s, surface, &info) ||
        !info.resident) {
        return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
    }

    if (surface->dxvk_surface == NULL || level >= surface->mip_count ||
        image->data == NULL) {
        return VMSVGA3D_D3D9_ACCEL_FAILED;
    }

    /* D3D9 vertex and index buffers are input-only in this backend.  Every
     * mutation originates in the CPU shadow; deferred native uploads are
     * flushed before D3D9 draws, so there is no newer GPU copy to read back. */
    if (vmsvga3d_d3d9_transfer_buffer(&info)) {
        return level == 0 ? VMSVGA3D_D3D9_ACCEL_COMPLETE
                          : VMSVGA3D_D3D9_ACCEL_FAILED;
    }

    if (!vmsvga3d_dxvk_readback_image(s->dxvk, surface->dxvk_surface, surface->format, level,
                                      image)) {
        return VMSVGA3D_D3D9_ACCEL_FAILED;
    }

    return VMSVGA3D_D3D9_ACCEL_COMPLETE;
}

VMSVGA3DD3D9AccelResult vmsvga3d_d3d9_runtime_readback_surface_rects(
    struct vmsvga_state_s *s, VMSVGA3DSurface *surface,
    VMSVGA3DSurfaceImage *image, uint32_t level, const SVGA3dRect *rects,
    uint32_t rect_count, uint32_t bytes_per_pixel, uint8_t *secondary_data,
    uint32_t secondary_row_pitch, uint32_t secondary_data_size)
{
    VMSVGA3DD3D9TransferSurface info;
    VMSVGA3DD3D9Rect *d3d_rects;
    uint32_t i;
    bool success;

    if (s == NULL || surface == NULL || image == NULL || rects == NULL ||
        rect_count == 0 || bytes_per_pixel == 0 ||
        !vmsvga3d_dxvk_ready(s->dxvk) ||
        !vmsvga3d_d3d9_transfer_surface_info(s, surface, &info) ||
        !info.resident) {
        return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
    }

    if (surface->dxvk_surface == NULL || surface->multisample_count > 1 ||
        level >= surface->mip_count || image->data == NULL ||
        image->pitch == 0 || image->data_size == 0 || image->size.depth != 1 ||
        info.block_width != 1 || info.block_height != 1 ||
        info.block_depth != 1 || info.bytes_per_block != bytes_per_pixel) {
        return VMSVGA3D_D3D9_ACCEL_FAILED;
    }

    /* The rectangle helper copies native bytes directly.  Converted RGBA
     * must use the full-image readback wrapper so channel order is restored. */
    if (info.format == D3D9_FMT_A8R8G8B8 &&
        surface->format == SVGA3D_R8G8B8A8_UNORM) {
        return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
    }

    d3d_rects = g_try_new(VMSVGA3DD3D9Rect, rect_count);
    if (d3d_rects == NULL) {
        return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
    }

    for (i = 0; i < rect_count; i++) {
        uint64_t right = (uint64_t)rects[i].x + rects[i].w;
        uint64_t bottom = (uint64_t)rects[i].y + rects[i].h;

        if (rects[i].w == 0 || rects[i].h == 0 ||
            rects[i].x > INT32_MAX || rects[i].y > INT32_MAX ||
            right > INT32_MAX || bottom > INT32_MAX ||
            right > image->size.width || bottom > image->size.height) {
            g_free(d3d_rects);
            return VMSVGA3D_D3D9_ACCEL_FAILED;
        }
        vmsvga3d_d3d9_rect(&rects[i], &d3d_rects[i]);
    }

    success = vmsvga3d_dxvk_surface_readback_rects(
        s->dxvk, surface->dxvk_surface, level, d3d_rects, rect_count,
        image->size.width, image->size.height, image->data, bytes_per_pixel,
        image->pitch, image->data_size, secondary_data, secondary_row_pitch,
        secondary_data_size);
    g_free(d3d_rects);

    return success ? VMSVGA3D_D3D9_ACCEL_COMPLETE :
                     VMSVGA3D_D3D9_ACCEL_FAILED;
}

static bool vmsvga3d_surface_shadow_zero(const VMSVGA3DSurface *surface)
{
    uint32_t level;

    if (surface == NULL || surface->mips == NULL || surface->mip_count == 0) {
        return false;
    }

    for (level = 0; level < surface->mip_count; level++) {
        const VMSVGA3DSurfaceImage *image = &surface->mips[level];
        uint32_t i;

        if (image->data == NULL || image->data_size == 0) {
            return false;
        }
        for (i = 0; i < image->data_size; i++) {
            if (image->data[i] != 0) {
                return false;
            }
        }
    }

    return true;
}

static bool vmsvga3d_dxvk_initialize_msaa_zero_color(
    struct vmsvga_state_s *s, VMSVGA3DSurface *surface)
{
    VMSVGA3DDxvkSurface *targets[8] = { 0 };
    uint32_t levels[8] = { 0 };
    VMSVGA3DD3D9Rect scissor;

    if (s == NULL || surface == NULL || surface->dxvk_surface == NULL ||
        surface->multisample_count <= 1 || surface->mips == NULL ||
        surface->mip_count == 0 ||
        surface->mips[0].size.width > INT32_MAX ||
        surface->mips[0].size.height > INT32_MAX ||
        !vmsvga3d_surface_shadow_zero(surface)) {
        return false;
    }

    targets[0] = surface->dxvk_surface;
    scissor.left = 0;
    scissor.top = 0;
    scissor.right = (int32_t)surface->mips[0].size.width;
    scissor.bottom = (int32_t)surface->mips[0].size.height;

    if (!vmsvga3d_dxvk_clear(
            s->dxvk, targets, levels, NULL, 0, NULL, 0, &scissor,
            D3D9_CLEAR_TARGET, 0, 0.0f, 0)) {
        return false;
    }

    VMVGA_TRACE_LOCAL(
        VMVGA_TRACE_3D,
        "D3D9-MSAA sid=%u samples=%u init=zero-shadow result=OK",
        surface->sid, surface->multisample_count);
    return true;
}

static void vmsvga3d_legacy_surface_bindings_dirty(
    struct vmsvga_state_s *s, uint32_t sid)
{
    struct vmsvga3d_state_s *state;
    uint32_t cid;

    if (s == NULL || (state = s->svga3d) == NULL ||
        sid >= SVGA3D_MAX_SURFACE_IDS) {
        return;
    }

    for (cid = 0; cid < SVGA3D_MAX_CONTEXT_IDS; cid++) {
        VMSVGA3DContext *context = state->contexts[cid];
        uint32_t i;

        if (context == NULL) {
            continue;
        }

        for (i = 0; i < VMSVGA3D_MAX_SAMPLERS; i++) {
            VMSVGA3DStateValue *binding =
                &context->texture_state[i][SVGA3D_TS_BIND_TEXTURE];

            if (binding->valid && binding->value == sid) {
                context->legacy_texture_state_dirty[i] |=
                    UINT64_C(1) << SVGA3D_TS_BIND_TEXTURE;
                context->legacy_pipeline_dirty |=
                    VMSVGA3D_LEGACY_PIPELINE_DIRTY_TEXTURES;
            }
        }

        for (i = 0; i < SVGA3D_RT_MAX; i++) {
            if (context->render_targets[i].sid == sid) {
                context->legacy_target_dirty |= UINT32_C(1) << i;
                context->legacy_pipeline_dirty |=
                    VMSVGA3D_LEGACY_PIPELINE_DIRTY_TARGETS;
                if (i >= SVGA3D_RT_COLOR0 && i <= SVGA3D_RT_COLOR3) {
                    context->legacy_viewport_dirty = true;
                    context->legacy_scissor_dirty = true;
                    context->legacy_pipeline_dirty |=
                        VMSVGA3D_LEGACY_PIPELINE_DIRTY_FIXED;
                }
            }
        }
    }
}

static void vmsvga3d_legacy_surface_evict(struct vmsvga_state_s *s,
                                           VMSVGA3DSurface *surface)
{
    if (surface == NULL || surface->dxvk_surface == NULL) {
        return;
    }

    /*
     * A D3D9 buffer Lock also serializes earlier draws that may still consume
     * the resource.  Preserve that ordering before any handoff or fallback
     * evicts a buffer with guest writes pending in the CPU shadow.
     */
    if (s != NULL && vmsvga3d_dxvk_ready(s->dxvk) &&
        !vmsvga3d_dxvk_surface_flush_buffer_range(
            s->dxvk, surface->dxvk_surface,
            surface->mip_count == 1 && surface->mips != NULL
                ? surface->mips[0].data : NULL,
            surface->mip_count == 1 && surface->mips != NULL
                ? surface->mips[0].data_size : 0, false,
            VMSVGA3D_DXVK_BUFFER_FLUSH_EVICT)) {
        VMVGA_TRACE_LOCAL(
            VMVGA_TRACE_3D,
            "D3D9-BUFFER sid=%u stage=evict-flush result=FAIL",
            surface->sid);
    }
    vmsvga3d_legacy_surface_bindings_dirty(s, surface->sid);
    vmsvga3d_dxvk_surface_evict(surface->dxvk_surface);
}

static void vmsvga3d_dxvk_sync_surface_from_cpu(struct vmsvga_state_s *s,
                                                VMSVGA3DSurface *surface)
{
    VMSVGA3DD3D9TransferSurface info;
    uint32_t level;

    if (s == NULL || surface == NULL || surface->dxvk_surface == NULL ||
        !vmsvga3d_dxvk_ready(s->dxvk) ||
        !vmsvga3d_d3d9_transfer_surface_info(s, surface, &info) ||
        !info.resident) {
        return;
    }

    if (info.resource_type == VMSVGA3D_D3D9_HOST_RESOURCE_TEXTURE ||
        info.resource_type == VMSVGA3D_D3D9_HOST_RESOURCE_CUBE_TEXTURE ||
        info.resource_type == VMSVGA3D_D3D9_HOST_RESOURCE_VOLUME_TEXTURE) {
        for (level = 0; level < surface->mip_count; level++) {
            if (!vmsvga3d_dxvk_upload_image(s->dxvk, surface->dxvk_surface, surface->format, level,
                                            &surface->mips[level])) {
                vmsvga3d_legacy_surface_evict(s, surface);
                return;
            }
        }
        return;
    }

    if (info.resource_type == VMSVGA3D_D3D9_HOST_RESOURCE_SURFACE &&
        surface->mip_count == 1 &&
        vmsvga3d_dxvk_upload_image(s->dxvk, surface->dxvk_surface, surface->format, 0,
                                   &surface->mips[0])) {
        return;
    }

    vmsvga3d_legacy_surface_evict(s, surface);
}

static void vmsvga3d_dxvk_sync_clear_targets_from_cpu(
    struct vmsvga_state_s *s, uint32_t cid, SVGA3dClearFlag clear_flags)
{
    VMSVGA3DContext *context = vmsvga3d_context(s, cid);
    uint32_t type;

    if (context == NULL || s->svga3d == NULL) {
        return;
    }

    if (clear_flags & SVGA3D_CLEAR_COLOR) {
        for (type = SVGA3D_RT_COLOR0; type <= SVGA3D_RT_COLOR7; type++) {
            uint32_t sid = context->render_targets[type].sid;

            if (sid != SVGA3D_INVALID_ID && sid < SVGA3D_MAX_SURFACE_IDS) {
                vmsvga3d_dxvk_sync_surface_from_cpu(s, s->svga3d->surfaces[sid]);
            }
        }
    }

    if (clear_flags & SVGA3D_CLEAR_DEPTH) {
        uint32_t sid = context->render_targets[SVGA3D_RT_DEPTH].sid;

        if (sid != SVGA3D_INVALID_ID && sid < SVGA3D_MAX_SURFACE_IDS) {
            vmsvga3d_dxvk_sync_surface_from_cpu(s, s->svga3d->surfaces[sid]);
        }
    }

    if (clear_flags & SVGA3D_CLEAR_STENCIL) {
        uint32_t sid = context->render_targets[SVGA3D_RT_STENCIL].sid;

        if (sid != SVGA3D_INVALID_ID && sid < SVGA3D_MAX_SURFACE_IDS &&
            (!(clear_flags & SVGA3D_CLEAR_DEPTH) ||
             sid != context->render_targets[SVGA3D_RT_DEPTH].sid)) {
            vmsvga3d_dxvk_sync_surface_from_cpu(s, s->svga3d->surfaces[sid]);
        }
    }
}

static bool vmsvga3d_dxvk_handoff_d3d11_to_shadow(
    struct vmsvga_state_s *s, VMSVGA3DSurface *surface)
{
    uint32_t subresource;
    bool result = false;

    if (s == NULL || surface == NULL || surface->dxvk_surface == NULL ||
        !vmsvga3d_dxvk_d3d11_surface_resident(surface->dxvk_surface)) {
        return true;
    }

    if (s->svga3d != NULL &&
        s->svga3d->active_screen_target_sid == surface->sid &&
        !vmsvga3d_screen_target_quiesce_live(s)) {
        goto out;
    }

    if (surface->mips == NULL) {
        goto out;
    }

    for (subresource = 0; subresource < surface->mip_count; subresource++) {
        if (!vmsvga3d_d3d11_readback_shadow_image(
                s, surface, &surface->mips[subresource], subresource)) {
            VMVGA_TRACE_LOCAL(
                VMVGA_TRACE_3D,
                "COHERENCE op=handoff sid=%u from=d3d11 to=d3d9 sub=%u result=FAIL",
                surface->sid, subresource);
            goto out;
        }
    }

    vmsvga3d_legacy_surface_evict(s, surface);
    VMVGA_TRACE_LOCAL(
        VMVGA_TRACE_3D,
        "COHERENCE op=handoff sid=%u from=d3d11 to=d3d9 subresources=%u result=OK",
        surface->sid, surface->mip_count);
    result = true;

out:
    return result;
}

static bool vmsvga3d_dxvk_materialize_surface_ex(
    struct vmsvga_state_s *s, VMSVGA3DSurface *surface,
    VMSVGA3DD3D9ResourceUse use, bool upload_cpu, bool allow_native)
{
    VMSVGA3DD3D9ResourcePlan plan;
    VMSVGA3DD3D9TransferSurface before = { 0 };
    VMSVGA3DD3D9TransferSurface info;
    bool compatible = false;

    if (s == NULL || surface == NULL || surface->dxvk_surface == NULL ||
        !vmsvga3d_dxvk_handoff_d3d11_to_shadow(s, surface) ||
        !vmsvga3d_d3d9_transfer_surface_info(s, surface, &before) ||
        !vmsvga3d_dxvk_resource_plan(s, surface, use,
            allow_native && !(before.resident &&
                before.format == D3D9_FMT_A8R8G8B8 &&
                vmsvga3d_video_yuv(surface->format)), &plan)) {
        return false;
    }

    switch (use) {
    case VMSVGA3D_D3D9_RESOURCE_USE_TEXTURE:
        switch (plan.primary.resource_type) {
        case D3D9_RTYPE_TEXTURE:
            compatible = before.resource_type ==
                         VMSVGA3D_D3D9_HOST_RESOURCE_TEXTURE;
            break;
        case D3D9_RTYPE_CUBE_TEXTURE:
            compatible = before.resource_type ==
                         VMSVGA3D_D3D9_HOST_RESOURCE_CUBE_TEXTURE;
            break;
        case D3D9_RTYPE_VOLUME_TEXTURE:
            compatible = before.resource_type ==
                         VMSVGA3D_D3D9_HOST_RESOURCE_VOLUME_TEXTURE;
            break;
        default:
            break;
        }
        break;
    case VMSVGA3D_D3D9_RESOURCE_USE_COLOR_TARGET:
        if (plan.primary.resource_type == D3D9_RTYPE_CUBE_TEXTURE) {
            compatible =
                before.resource_type ==
                    VMSVGA3D_D3D9_HOST_RESOURCE_CUBE_TEXTURE &&
                (before.usage & D3D9_USAGE_RENDERTARGET) != 0;
        } else {
            compatible =
                (before.resource_type == VMSVGA3D_D3D9_HOST_RESOURCE_TEXTURE ||
                 before.resource_type == VMSVGA3D_D3D9_HOST_RESOURCE_SURFACE) &&
                (before.usage & D3D9_USAGE_RENDERTARGET) != 0;
        }
        break;
    case VMSVGA3D_D3D9_RESOURCE_USE_DEPTH_TARGET:
        if (plan.primary.resource_type == D3D9_RTYPE_TEXTURE) {
            compatible =
                (before.resource_type == VMSVGA3D_D3D9_HOST_RESOURCE_TEXTURE &&
                 before.format == plan.primary.format &&
                 (before.usage & D3D9_USAGE_DEPTHSTENCIL) != 0) ||
                (plan.has_surface_fallback && plan.surface_fallback.valid &&
                 before.resource_type == VMSVGA3D_D3D9_HOST_RESOURCE_SURFACE &&
                 before.format == plan.surface_fallback.format &&
                 (before.usage & D3D9_USAGE_DEPTHSTENCIL) != 0);
        } else {
            compatible =
                before.resource_type == VMSVGA3D_D3D9_HOST_RESOURCE_SURFACE &&
                before.format == plan.primary.format &&
                (before.usage & D3D9_USAGE_DEPTHSTENCIL) != 0;
        }
        break;
    default:
        break;
    }

    if (compatible && use != VMSVGA3D_D3D9_RESOURCE_USE_DEPTH_TARGET &&
        before.format != plan.primary.format) {
        compatible = false;
    }

    if (before.resident && !compatible) {
        /* Serialize pending input-buffer updates before materialization can
         * evict an incompatible D3D9 resource.  Buffer readback itself is a
         * no-op because the CPU shadow is authoritative. */
        if ((before.resource_type ==
                 VMSVGA3D_D3D9_HOST_RESOURCE_VERTEX_BUFFER ||
             before.resource_type ==
                 VMSVGA3D_D3D9_HOST_RESOURCE_INDEX_BUFFER) &&
            !vmsvga3d_dxvk_surface_flush_buffer_range(
                s->dxvk, surface->dxvk_surface,
                surface->mip_count == 1 && surface->mips != NULL
                    ? surface->mips[0].data : NULL,
                surface->mip_count == 1 && surface->mips != NULL
                    ? surface->mips[0].data_size : 0, false,
                VMSVGA3D_DXVK_BUFFER_FLUSH_REPLACE)) {
            return false;
        }
        /* Preserve GPU-written RGB contents before changing resource use or
         * promoting a swapchain X8R8G8B8 partner to A8R8G8B8.  Native
         * input-only video simply retains the authoritative shadow. */
        if ((vmsvga3d_video_yuv(surface->format) ||
             (upload_cpu && surface->d3d9_swapchain_alpha_promoted &&
              surface->multisample_count <= 1 && surface->mip_count == 1 &&
              surface->mips != NULL &&
              before.format == D3D9_FMT_X8R8G8B8 &&
              plan.primary.format == D3D9_FMT_A8R8G8B8 &&
              (before.has_bounce ||
               ((before.usage & D3D9_USAGE_RENDERTARGET) == 0 &&
                before.resource_type !=
                    VMSVGA3D_D3D9_HOST_RESOURCE_SURFACE)))) &&
            !vmsvga3d_dxvk_readback_image(s->dxvk, surface->dxvk_surface,
                surface->format, 0, &surface->mips[0])) {
            return false;
        }
        vmsvga3d_legacy_surface_bindings_dirty(s, surface->sid);
    }

    if (!vmsvga3d_dxvk_surface_materialize(s->dxvk, surface->dxvk_surface,
                                           &plan) ||
        !vmsvga3d_d3d9_transfer_surface_info(s, surface, &info) ||
        !info.resident) {
        if (vmsvga3d_video_yuv(surface->format) &&
            plan.primary.format == plan.requested_format) {
            return vmsvga3d_dxvk_materialize_surface_ex(
                s, surface, use, upload_cpu, false);
        }
        return false;
    }

    if (upload_cpu && (!before.resident || !compatible)) {
        /* Native D3D9 CreateDepthStencilSurface targets (whether planned
         * directly for non-texture/MSAA depth buffers or via INTZ surface
         * fallback) have no SYSTEMMEM bounce surface and cannot be locked or
         * populated via UpdateSurface.  Keep them resident without attempting
         * a CPU-shadow upload that would immediately fail and evict them. */
        bool native_depth_surface =
            use == VMSVGA3D_D3D9_RESOURCE_USE_DEPTH_TARGET &&
            info.resource_type == VMSVGA3D_D3D9_HOST_RESOURCE_SURFACE &&
            (info.usage & D3D9_USAGE_DEPTHSTENCIL) != 0 &&
            !info.has_bounce &&
            ((plan.primary.resource_type == D3D9_RTYPE_SURFACE &&
              info.format == plan.primary.format) ||
             (plan.has_surface_fallback && plan.surface_fallback.valid &&
              info.format == plan.surface_fallback.format));

        if (native_depth_surface) {
            return true;
        }
        if (surface->multisample_count > 1 &&
            use == VMSVGA3D_D3D9_RESOURCE_USE_COLOR_TARGET &&
            !info.has_bounce) {
            if (vmsvga3d_dxvk_initialize_msaa_zero_color(s, surface)) {
                return true;
            }
            VMVGA_TRACE_LOCAL(
                VMVGA_TRACE_3D,
                "D3D9-MSAA sid=%u samples=%u init=cpu-shadow "
                "result=UNSUPPORTED",
                surface->sid, surface->multisample_count);
        }
        vmsvga3d_dxvk_sync_surface_from_cpu(s, surface);
        if (!vmsvga3d_d3d9_transfer_surface_info(s, surface, &info) ||
            !info.resident) {
            if (vmsvga3d_video_yuv(surface->format) &&
                plan.primary.format == plan.requested_format) {
                return vmsvga3d_dxvk_materialize_surface_ex(
                    s, surface, use, upload_cpu, false);
            }
            return false;
        }
    }

    return true;
}

static bool vmsvga3d_dxvk_materialize_surface(
    struct vmsvga_state_s *s, VMSVGA3DSurface *surface,
    VMSVGA3DD3D9ResourceUse use, bool upload_cpu)
{
    return vmsvga3d_dxvk_materialize_surface_ex(
        s, surface, use, upload_cpu, true);
}

static bool vmsvga3d_dxvk_materialize_texture(struct vmsvga_state_s *s,
                                               VMSVGA3DSurface *surface)
{
    return vmsvga3d_dxvk_materialize_surface(
        s, surface, VMSVGA3D_D3D9_RESOURCE_USE_TEXTURE, true);
}

static bool vmsvga3d_dxvk_materialize_buffer_bounded(
    struct vmsvga_state_s *s, VMSVGA3DSurface *surface,
    VMSVGA3DD3D9ResourceUse use, uint32_t index_width, uint32_t max_needed_end)
{
    VMSVGA3DD3D9SurfaceInfo info = { 0 };
    VMSVGA3DD3D9ResourceCaps caps = { 0 };
    VMSVGA3DD3D9ResourcePlan plan;
    VMSVGA3DD3D9TransferSurface before = { 0 };
    bool compatible = false;
    bool index_buffer;
    uint32_t native_format;

    if (s == NULL || surface == NULL || surface->dxvk_surface == NULL ||
        surface->storage_bytes == 0 || surface->storage_bytes > UINT32_MAX ||
        (use != VMSVGA3D_D3D9_RESOURCE_USE_VERTEX_BUFFER &&
         use != VMSVGA3D_D3D9_RESOURCE_USE_INDEX_BUFFER)) {
        return false;
    }

    index_buffer = use == VMSVGA3D_D3D9_RESOURCE_USE_INDEX_BUFFER;
    if (index_buffer && index_width != sizeof(uint16_t) &&
        index_width != sizeof(uint32_t)) {
        return false;
    }
    native_format = index_buffer ? vmsvga3d_d3d9_index_format(index_width) : 0;

    /* The overwhelmingly common draw path already has the requested native
     * D3D9 buffer resident.  Check that directly before walking the D3D11
     * handoff, CPU shadow, resource-plan and materialization machinery.
     * Guest updates are coalesced in the CPU shadow and flushed on demand;
     * CPU-only fallback writes evict the resource. */
    if (vmsvga3d_dxvk_d3d9_buffer_compatible(
            surface->dxvk_surface, index_buffer,
            (uint32_t)surface->storage_bytes, native_format)) {
        /*
         * UPDATE_GB_IMAGE has already applied guest writes to the CPU shadow.
         * Flush the coalesced dirty span immediately before this draw binds
         * the resident D3D9 buffer; until this point the native copy is stale.
         */
        if (!vmsvga3d_dxvk_surface_flush_buffer_range_bounded(
                s->dxvk, surface->dxvk_surface,
                surface->mip_count == 1 && surface->mips != NULL
                    ? surface->mips[0].data : NULL,
                surface->mip_count == 1 && surface->mips != NULL
                    ? surface->mips[0].data_size : 0, true,
                VMSVGA3D_DXVK_BUFFER_FLUSH_DRAW, max_needed_end)) {
            return false;
        }
        return true;
    }

    if (!vmsvga3d_dxvk_handoff_d3d11_to_shadow(s, surface) ||
        surface->mip_count != 1 || surface->mips == NULL ||
        surface->mips[0].data == NULL ||
        surface->mips[0].data_size < surface->storage_bytes ||
        !vmsvga3d_d3d9_transfer_surface_info(s, surface, &before)) {
        return false;
    }

    info.surface_flags = surface->surface_flags;
    info.format = surface->format;
    info.size = surface->mips[0].size;
    info.mip_levels = 1;
    info.multisample_count = surface->multisample_count;
    info.autogen_filter = surface->autogen_filter;
    info.surface_bytes = (uint32_t)surface->storage_bytes;
    info.index_width = index_width;

    if (!vmsvga3d_d3d9_resource_plan(&info, use, &caps, &plan)) {
        return false;
    }

    if (before.resident) {
        compatible = vmsvga3d_dxvk_d3d9_buffer_compatible(
            surface->dxvk_surface, index_buffer,
            (uint32_t)surface->storage_bytes, native_format);
        if ((before.resource_type ==
                 VMSVGA3D_D3D9_HOST_RESOURCE_VERTEX_BUFFER ||
             before.resource_type ==
                 VMSVGA3D_D3D9_HOST_RESOURCE_INDEX_BUFFER) &&
            !compatible &&
            !vmsvga3d_dxvk_surface_flush_buffer_range(
                s->dxvk, surface->dxvk_surface, surface->mips[0].data,
                surface->mips[0].data_size, false,
                VMSVGA3D_DXVK_BUFFER_FLUSH_REPLACE)) {
            return false;
        }
    }

    if (!vmsvga3d_dxvk_surface_materialize(s->dxvk, surface->dxvk_surface,
                                           &plan)) {
        return false;
    }

    /* A compatible resident D3D9 buffer already contains the authoritative
     * contents. Guest writes are either flushed from the pending range by the
     * resident fast path above or the resource is recreated from the CPU shadow.
     * Re-uploading the full shadow here would discard/rename an unchanged
     * dynamic buffer on every draw. */
    if (compatible) {
        return true;
    }

    if (!vmsvga3d_dxvk_surface_upload_buffer(
            s->dxvk, surface->dxvk_surface, surface->mips[0].data,
            (uint32_t)surface->storage_bytes)) {
        /* Do not leave a newly materialized but uninitialized buffer resident;
         * the next draw must recreate it from the authoritative CPU shadow. */
        vmsvga3d_dxvk_surface_evict(surface->dxvk_surface);
        return false;
    }

    return true;
}

static bool vmsvga3d_dxvk_materialize_buffer(
    struct vmsvga_state_s *s, VMSVGA3DSurface *surface,
    VMSVGA3DD3D9ResourceUse use, uint32_t index_width)
{
    return vmsvga3d_dxvk_materialize_buffer_bounded(
        s, surface, use, index_width, UINT32_MAX);
}

static bool vmsvga3d_dxvk_surface_level_index(
    VMSVGA3DSurface *surface, const SVGA3dSurfaceImageId *image_id,
    VMSVGA3DSurfaceImage **image, uint32_t *level)
{
    if (surface == NULL || image_id == NULL || image == NULL || level == NULL ||
        !vmsvga3d_surface_image(surface, image_id, image) ||
        *image < surface->mips || *image >= surface->mips + surface->mip_count) {
        return false;
    }

    *level = (uint32_t)(*image - surface->mips);

    return true;
}

static bool vmsvga3d_dxvk_box_rect(uint32_t x, uint32_t y, uint32_t width,
                                   uint32_t height,
                                   VMSVGA3DD3D9Rect *rect)
{
    uint64_t right = (uint64_t)x + width;
    uint64_t bottom = (uint64_t)y + height;

    if (rect == NULL || x > INT32_MAX || y > INT32_MAX ||
        right > INT32_MAX || bottom > INT32_MAX) {
        return false;
    }

    rect->left = (int32_t)x;
    rect->top = (int32_t)y;
    rect->right = (int32_t)right;
    rect->bottom = (int32_t)bottom;

    return true;
}

static bool vmsvga3d_dxvk_bind_context_target(
    struct vmsvga_state_s *s, const SVGA3dSurfaceImageId *target,
    VMSVGA3DD3D9ResourceUse use, uint32_t color_index, bool depth_stencil,
    bool allow_unbind)
{
    VMSVGA3DSurface *surface;
    VMSVGA3DSurfaceImage *image;
    uint32_t level;

    if (s == NULL || target == NULL || s->svga3d == NULL) {
        return false;
    }

    if (target->sid == SVGA3D_INVALID_ID) {
        if (!allow_unbind) {
            return false;
        }
        return depth_stencil
                   ? vmsvga3d_dxvk_set_depth_stencil(s->dxvk, NULL, 0)
                   : vmsvga3d_dxvk_set_render_target(s->dxvk, color_index, NULL,
                                                      0);
    }

    if (target->sid >= SVGA3D_MAX_SURFACE_IDS) {
        return false;
    }

    surface = s->svga3d->surfaces[target->sid];
    if ((VMVGA_TRACE_DEEP_D3D9_STATE || vmsvga_trace_detail_enabled(s))) {
        VMVGA_TRACE_LOCAL(
            VMVGA_TRACE_3D,
            "D3D9-TARGET bind sid=%u face=%u mip=%u use=%u depth=%u surface=%p",
            target->sid, target->face, target->mipmap, use, depth_stencil,
            surface);
    }

    if (!vmsvga3d_dxvk_surface_level_index(surface, target, &image, &level)) {
        VMVGA_TRACE_LOCAL(
            VMVGA_TRACE_3D,
            "D3D9-TARGET fail sid=%u stage=surface-level-index", target->sid);
        return false;
    }

    if ((VMVGA_TRACE_DEEP_D3D9_STATE || vmsvga_trace_detail_enabled(s))) {
        VMVGA_TRACE_LOCAL(
            VMVGA_TRACE_3D,
            "D3D9-TARGET image sid=%u level=%u image=%p",
            target->sid, level, image);
    }

    if (!vmsvga3d_dxvk_materialize_surface(s, surface, use, true)) {
        VMVGA_TRACE_LOCAL(VMVGA_TRACE_3D, "D3D9-TARGET fail sid=%u stage=materialize", target->sid);
        return false;
    }

    if ((VMVGA_TRACE_DEEP_D3D9_STATE || vmsvga_trace_detail_enabled(s))) {
        VMVGA_TRACE_LOCAL(
            VMVGA_TRACE_3D,
            "D3D9-TARGET materialized sid=%u dxvk_surface=%p",
            target->sid, surface->dxvk_surface);
    }

    if (depth_stencil) {
        if (!vmsvga3d_dxvk_set_depth_stencil(s->dxvk,
                                             surface->dxvk_surface, level)) {
            VMVGA_TRACE_LOCAL(VMVGA_TRACE_3D,
                               "D3D9-TARGET fail sid=%u stage=set-depth",
                               target->sid);
            return false;
        }
    } else {
        if (!vmsvga3d_dxvk_set_render_target(s->dxvk, color_index,
                                             surface->dxvk_surface, level)) {
            VMVGA_TRACE_LOCAL(VMVGA_TRACE_3D,
                               "D3D9-TARGET fail sid=%u stage=set-color",
                               target->sid);
            return false;
        }
    }

    return true;
}

static bool vmsvga3d_dxvk_apply_context_targets(
    struct vmsvga_state_s *s, VMSVGA3DContext *context, bool full_replay)
{
    const SVGA3dSurfaceImageId *depth;
    const SVGA3dSurfaceImageId *stencil;
    uint32_t dirty;
    uint32_t type;

    if (s == NULL || context == NULL) {
        return false;
    }

    dirty = context->legacy_target_dirty;
    for (type = SVGA3D_RT_COLOR0; type <= SVGA3D_RT_COLOR3; type++) {
        if (!full_replay && (dirty & (UINT32_C(1) << type)) == 0) {
            continue;
        }
        if (!vmsvga3d_dxvk_bind_context_target(
                s, &context->render_targets[type],
                VMSVGA3D_D3D9_RESOURCE_USE_COLOR_TARGET,
                type - SVGA3D_RT_COLOR0, false, type != SVGA3D_RT_COLOR0)) {
            return false;
        }
    }

    depth = &context->render_targets[SVGA3D_RT_DEPTH];
    stencil = &context->render_targets[SVGA3D_RT_STENCIL];

    /* DEPTH and STENCIL share the one native D3D9 depth/stencil slot.  If
     * either guest binding changes, replay the pair in VMware enum order so a
     * valid STENCIL target still wins after DEPTH. */
    if (full_replay ||
        (dirty & ((UINT32_C(1) << SVGA3D_RT_DEPTH) |
                  (UINT32_C(1) << SVGA3D_RT_STENCIL))) != 0) {
        if (!vmsvga3d_dxvk_bind_context_target(
                s, depth, VMSVGA3D_D3D9_RESOURCE_USE_DEPTH_TARGET, 0, true,
                true)) {
            return false;
        }

        if (stencil->sid != SVGA3D_INVALID_ID &&
            !vmsvga3d_dxvk_bind_context_target(
                s, stencil, VMSVGA3D_D3D9_RESOURCE_USE_DEPTH_TARGET, 0, true,
                false)) {
            return false;
        }
    }

    context->legacy_target_dirty = 0;
    context->legacy_pipeline_dirty &=
        ~VMSVGA3D_LEGACY_PIPELINE_DIRTY_TARGETS;
    return true;
}

static bool vmsvga3d_dxvk_apply_context_viewport(
    struct vmsvga_state_s *s, VMSVGA3DContext *context)
{
    VMSVGA3DD3D9Viewport viewport = { .min_z = 0.0f, .max_z = 1.0f };
    const SVGA3dSurfaceImageId *target;
    VMSVGA3DSurface *surface;
    VMSVGA3DSurfaceImage *image;

    if (context->viewport_valid) {
        vmsvga3d_d3d9_apply_viewport(&viewport, &context->viewport);
    } else if (context->z_range_valid) {
        target = &context->render_targets[SVGA3D_RT_COLOR0];
        if (s == NULL || s->svga3d == NULL || target->sid == SVGA3D_INVALID_ID ||
            target->sid >= SVGA3D_MAX_SURFACE_IDS) {
            return false;
        }
        surface = s->svga3d->surfaces[target->sid];
        if (!vmsvga3d_surface_image(surface, target, &image)) {
            return false;
        }
        viewport.width = image->size.width;
        viewport.height = image->size.height;
    } else {
        return true;
    }

    if (context->z_range_valid) {
        vmsvga3d_d3d9_apply_z_range(&viewport, &context->z_range);
    }

    return viewport.width != 0 && viewport.height != 0 &&
           vmsvga3d_dxvk_set_viewport(s->dxvk, &viewport);
}

static bool vmsvga3d_dxvk_apply_context_fixed_state(
    struct vmsvga_state_s *s, VMSVGA3DContext *context, bool full_replay)
{
    bool render_state_dirty = false;
    uint32_t i;

    for (i = 0; i < VMSVGA3D_LEGACY_RS_DIRTY_WORDS; i++) {
        render_state_dirty |= context->legacy_render_state_dirty[i] != 0;
    }
    if (!full_replay && !context->legacy_viewport_dirty &&
        !context->legacy_scissor_dirty && context->legacy_transform_dirty == 0 &&
        !render_state_dirty && context->legacy_material_dirty == 0 &&
        context->legacy_light_data_dirty == 0 &&
        context->legacy_light_enable_dirty == 0 &&
        context->legacy_clip_plane_dirty == 0) {
        return true;
    }

    if (full_replay || context->legacy_viewport_dirty) {
        if (!vmsvga3d_dxvk_apply_context_viewport(s, context)) {
            VMVGA_TRACE_LOCAL(VMVGA_TRACE_3D, "D3D9-FIXED fail stage=viewport");
            return false;
        }
    }

    if ((full_replay || context->legacy_scissor_dirty) &&
        context->scissor_valid) {
        VMSVGA3DD3D9Rect rect;

        vmsvga3d_d3d9_rect(&context->scissor, &rect);
        if (!vmsvga3d_dxvk_set_scissor(s->dxvk, &rect)) {
            VMVGA_TRACE_LOCAL(VMVGA_TRACE_3D,
                    "D3D9-FIXED fail stage=scissor rect=%d,%d-%d,%d",
                    rect.left, rect.top, rect.right, rect.bottom);
            return false;
        }
    }

    if (full_replay || context->legacy_transform_dirty != 0) {
        uint64_t mask;

        QEMU_BUILD_BUG_ON(SVGA3D_TRANSFORM_MAX >= 64);
        mask = (UINT64_C(1) << SVGA3D_TRANSFORM_MAX) -
               (UINT64_C(1) << SVGA3D_TRANSFORM_MIN);
        if (!full_replay) {
            mask &= context->legacy_transform_dirty;
        }

        while (mask != 0) {
            uint32_t d3d_transform;

            i = (uint32_t)ctz64(mask);
            mask &= mask - 1u;

            if (!context->transform[i].valid) {
                continue;
            }

            if (!vmsvga3d_d3d9_transform_type((SVGA3dTransformType)i,
                                              &d3d_transform)) {
                VMVGA_TRACE_LOCAL(
                    VMVGA_TRACE_3D,
                    "D3D9-FIXED fail stage=transform-translate "
                    "svga_transform=%u",
                    i);
                return false;
            }

            if (!vmsvga3d_dxvk_set_transform(
                    s->dxvk, d3d_transform, context->transform[i].matrix)) {
                VMVGA_TRACE_LOCAL(
                    VMVGA_TRACE_3D,
                    "D3D9-FIXED fail stage=transform-set svga_transform=%u "
                    "d3d_transform=%u",
                    i, d3d_transform);
                return false;
            }
        }
    }

    if (full_replay || render_state_dirty) {
        uint32_t word;

        QEMU_BUILD_BUG_ON(SVGA3D_RS_MIN >= 64);
        for (word = 0; word < VMSVGA3D_LEGACY_RS_DIRTY_WORDS; word++) {
            uint32_t base = word * 64u;
            uint32_t remaining =
                base < SVGA3D_RS_MAX ? (SVGA3D_RS_MAX - base) : 0u;
            uint64_t valid_mask = remaining >= 64u
                                      ? ~UINT64_C(0)
                                      : ((UINT64_C(1) << remaining) - 1u);
            uint64_t mask = full_replay
                                ? valid_mask
                                : (context->legacy_render_state_dirty[word] &
                                   valid_mask);

            if (word == 0 && SVGA3D_RS_MIN > 0) {
                mask &= ~((UINT64_C(1) << SVGA3D_RS_MIN) - 1u);
            }

            while (mask != 0) {
                VMSVGA3DD3D9RenderStatePlan plan;
                SVGA3dRenderState state = { 0 };
                VMSVGA3DD3D9TranslateResult translated;
                uint32_t op;

                i = base + (uint32_t)ctz64(mask);
                mask &= mask - 1u;

                if (!context->render_state[i].valid) {
                    continue;
                }

                state.state = i;
                state.uintValue = context->render_state[i].value;
                translated = vmsvga3d_d3d9_render_state(&state, &plan);

                if (translated == VMSVGA3D_D3D9_TRANSLATE_INVALID) {
                    VMVGA_TRACE_LOCAL(VMVGA_TRACE_3D,
                            "D3D9-FIXED fail stage=render-translate svga_state=%u "
                            "value=0x%08x",
                            i, state.uintValue);
                    return false;
                }

                if (translated == VMSVGA3D_D3D9_TRANSLATE_IGNORE) {
                    continue;
                }

                for (op = 0; op < plan.count; op++) {
                    if (!vmsvga3d_dxvk_set_render_state(s->dxvk,
                                                        plan.ops[op].state,
                                                        plan.ops[op].value)) {
                        VMVGA_TRACE_LOCAL(VMVGA_TRACE_3D,
                                "D3D9-FIXED fail stage=render-set svga_state=%u "
                                "svga_value=0x%08x d3d_state=%u d3d_value=0x%08x "
                                "op=%u/%u",
                                i, state.uintValue, plan.ops[op].state,
                                plan.ops[op].value, op, plan.count);
                        return false;
                    }
                }
            }
        }
    }

    if (full_replay || context->legacy_material_dirty != 0) {
        if (context->material[SVGA3D_FACE_FRONT].valid ||
            context->material[SVGA3D_FACE_FRONT_BACK].valid ||
            context->material[SVGA3D_FACE_BACK].valid) {
            SVGA3dFace face = context->material[SVGA3D_FACE_FRONT].valid
                                  ? SVGA3D_FACE_FRONT
                                  : (context->material[SVGA3D_FACE_FRONT_BACK].valid
                                         ? SVGA3D_FACE_FRONT_BACK
                                         : SVGA3D_FACE_BACK);
            VMSVGA3DD3D9Material material;

            if (!vmsvga3d_d3d9_material(face, &context->material[face].material,
                                         &material)) {
                VMVGA_TRACE_LOCAL(VMVGA_TRACE_3D,
                        "D3D9-FIXED fail stage=material-translate face=%u",
                        face);
                return false;
            }

            if (!vmsvga3d_dxvk_set_material(s->dxvk, &material)) {
                VMVGA_TRACE_LOCAL(VMVGA_TRACE_3D,
                        "D3D9-FIXED fail stage=material-set face=%u", face);
                return false;
            }
        }
    }

    if (full_replay || context->legacy_light_data_dirty != 0 ||
        context->legacy_light_enable_dirty != 0) {
        for (i = 0; i < SVGA3D_NUM_LIGHTS; i++) {
        if (context->light[i].data_valid &&
            (full_replay ||
             (context->legacy_light_data_dirty & (UINT32_C(1) << i)) != 0)) {
            VMSVGA3DD3D9Light light;

            if (!vmsvga3d_d3d9_light(&context->light[i].data, &light)) {
                VMVGA_TRACE_LOCAL(VMVGA_TRACE_3D,
                        "D3D9-FIXED fail stage=light-translate index=%u", i);
                return false;
            }

            if (!vmsvga3d_dxvk_set_light(s->dxvk, i, &light)) {
                VMVGA_TRACE_LOCAL(VMVGA_TRACE_3D,
                        "D3D9-FIXED fail stage=light-set index=%u", i);
                return false;
            }
        }

        if (context->light[i].enabled_valid &&
            (full_replay ||
             (context->legacy_light_enable_dirty & (UINT32_C(1) << i)) != 0) &&
            !vmsvga3d_dxvk_light_enable(s->dxvk, i,
                                        context->light[i].enabled != 0)) {
            VMVGA_TRACE_LOCAL(VMVGA_TRACE_3D,
                    "D3D9-FIXED fail stage=light-enable index=%u enabled=%u",
                    i, context->light[i].enabled != 0);
            return false;
        }
    }
    }

    if (full_replay || context->legacy_clip_plane_dirty != 0) {
        for (i = 0; i < VMSVGA3D_MAX_CLIP_PLANES; i++) {
        if (context->clip_plane[i].valid &&
            (full_replay ||
             (context->legacy_clip_plane_dirty & (UINT32_C(1) << i)) != 0) &&
            !vmsvga3d_dxvk_set_clip_plane(s->dxvk, i,
                                          context->clip_plane[i].plane)) {
            VMVGA_TRACE_LOCAL(VMVGA_TRACE_3D,
                    "D3D9-FIXED fail stage=clip-plane index=%u", i);
            return false;
        }
    }
    }

    context->legacy_viewport_dirty = false;
    context->legacy_scissor_dirty = false;
    context->legacy_transform_dirty = 0;
    memset(context->legacy_render_state_dirty, 0,
           sizeof(context->legacy_render_state_dirty));
    context->legacy_material_dirty = 0;
    context->legacy_light_data_dirty = 0;
    context->legacy_light_enable_dirty = 0;
    context->legacy_clip_plane_dirty = 0;
    context->legacy_pipeline_dirty &= ~VMSVGA3D_LEGACY_PIPELINE_DIRTY_FIXED;
    return true;
}

static uint32_t vmsvga3d_d3d9_texcoord_gen(uint32_t value)
{
    switch (value) {
    case SVGA3D_TEXCOORD_GEN_EYE_POSITION:
        return D3D9_TCI_CAMERASPACEPOSITION;
    case SVGA3D_TEXCOORD_GEN_EYE_NORMAL:
        return D3D9_TCI_CAMERASPACENORMAL;
    case SVGA3D_TEXCOORD_GEN_REFLECTIONVECTOR:
        return D3D9_TCI_CAMERASPACEREFLECTIONVECTOR;
    case SVGA3D_TEXCOORD_GEN_SPHERE:
        return D3D9_TCI_SPHEREMAP;
    case SVGA3D_TEXCOORD_GEN_OFF:
    default:
        return D3D9_TCI_PASSTHRU;
    }
}

static bool vmsvga3d_dxvk_apply_context_textures(
    struct vmsvga_state_s *s, VMSVGA3DContext *context, bool trace_3d,
    bool full_replay)
{
    uint32_t stage;
    uint32_t name;

    QEMU_BUILD_BUG_ON(SVGA3D_TS_MAX >= 64);
    for (stage = 0; stage < VMSVGA3D_MAX_SAMPLERS; stage++) {
        uint64_t mask;

        if (!full_replay && context->legacy_texture_state_dirty[stage] == 0) {
            continue;
        }
        mask = (UINT64_C(1) << SVGA3D_TS_MAX) - (UINT64_C(1) << SVGA3D_TS_MIN);
        if (!full_replay) {
            mask &= context->legacy_texture_state_dirty[stage];
        }
        if (stage < VMSVGA3D_D3D9_MAX_TEXTURE_STAGES) {
            mask &= ~((UINT64_C(1) << SVGA3D_TS_TEXCOORDINDEX) |
                      (UINT64_C(1) << SVGA3D_TS_TEXCOORDGEN));
        }

        while (mask != 0) {
            VMSVGA3DD3D9TextureStatePlan plan;
            SVGA3dTextureState state = { 0 };
            VMSVGA3DD3D9TranslateResult translated;

            name = (uint32_t)ctz64(mask);
            mask &= mask - 1u;

            if (!context->texture_state[stage][name].valid) {
                continue;
            }

            state.stage = stage;
            state.name = name;
            state.value = context->texture_state[stage][name].value;

            translated = vmsvga3d_d3d9_texture_state(&state, &plan);

            if (translated == VMSVGA3D_D3D9_TRANSLATE_INVALID) {
                VMVGA_TRACE_LOCAL_CACHED(
                    trace_3d,
                    "D3D9-TEXTURE stage=translate sampler=%u name=%u "
                    "value=0x%08x result=FAIL",
                    stage, name, state.value);
                return false;
            }

            if (translated == VMSVGA3D_D3D9_TRANSLATE_IGNORE) {
                continue;
            }

            switch (plan.action) {
            case VMSVGA3D_D3D9_TEXTURE_ACTION_BIND:
                if (plan.value == SVGA3D_INVALID_ID) {
                    if (!vmsvga3d_dxvk_set_texture(s->dxvk, plan.stage, NULL)) {
                        VMVGA_TRACE_LOCAL_CACHED(
                            trace_3d,
                            "D3D9-TEXTURE stage=unbind sampler=%u result=FAIL",
                            plan.stage);
                        return false;
                    }
                    VMVGA_TRACE_LOCAL_CACHED(
                        trace_3d && (VMVGA_TRACE_DEEP_D3D9_STATE || vmsvga_trace_detail_enabled(s)),
                        "D3D9-TEXTURE stage=unbind sampler=%u result=OK",
                        plan.stage);
                } else {
                    VMSVGA3DSurface *surface;

                    if (s->svga3d == NULL ||
                        plan.value >= SVGA3D_MAX_SURFACE_IDS) {
                        VMVGA_TRACE_LOCAL_CACHED(
                            trace_3d,
                            "D3D9-TEXTURE stage=lookup sampler=%u sid=%u "
                            "result=FAIL",
                            plan.stage, plan.value);
                        return false;
                    }

                    surface = s->svga3d->surfaces[plan.value];
                    if (surface == NULL) {
                        VMVGA_TRACE_LOCAL_CACHED(
                            trace_3d,
                            "D3D9-TEXTURE stage=lookup sampler=%u sid=%u "
                            "result=FAIL",
                            plan.stage, plan.value);
                        return false;
                    }

                    if (!vmsvga3d_dxvk_materialize_texture(s, surface)) {
                        VMVGA_TRACE_LOCAL_CACHED(
                            trace_3d,
                            "D3D9-TEXTURE stage=materialize sampler=%u sid=%u "
                            "format=%u result=FAIL",
                            plan.stage, surface->sid, (uint32_t)surface->format);
                        return false;
                    }

                    if (!vmsvga3d_dxvk_set_texture(
                            s->dxvk, plan.stage, surface->dxvk_surface)) {
                        VMVGA_TRACE_LOCAL_CACHED(
                            trace_3d,
                            "D3D9-TEXTURE stage=bind sampler=%u sid=%u "
                            "format=%u result=FAIL",
                            plan.stage, surface->sid, (uint32_t)surface->format);
                        return false;
                    }

                    if (trace_3d && (VMVGA_TRACE_DEEP_D3D9_STATE || vmsvga_trace_detail_enabled(s))) {
                        VMSVGA3DD3D9TransferSurface trace_info = { 0 };
                        const VMSVGA3DSurfaceImage *trace_image =
                            surface->mip_count != 0 && surface->mips != NULL
                                ? &surface->mips[0]
                                : NULL;
                        bool trace_info_ok =
                            vmsvga3d_d3d9_transfer_surface_info(
                                s, surface, &trace_info);

                        VMVGA_TRACE_LOCAL_CACHED(
                            true,
                            "D3D9-TEXTURE stage=bind sampler=%u sid=%u "
                            "format=%u size=%ux%ux%u pitch=%u data=%u "
                            "mips=%u storage=%llu resident=%u host_type=%u "
                            "host_format=%u result=OK",
                            plan.stage, surface->sid, (uint32_t)surface->format,
                            trace_image != NULL ? trace_image->size.width : 0,
                            trace_image != NULL ? trace_image->size.height : 0,
                            trace_image != NULL ? trace_image->size.depth : 0,
                            trace_image != NULL ? trace_image->pitch : 0,
                            trace_image != NULL ? trace_image->data_size : 0,
                            surface->mip_count,
                            (unsigned long long)surface->storage_bytes,
                            (trace_info_ok && trace_info.resident) ? 1u : 0u,
                            trace_info_ok
                                ? (uint32_t)trace_info.resource_type
                                : 0u,
                            trace_info_ok ? trace_info.format : 0);
                                            if (vmsvga_trace_detail_enabled(s)) {
                            if (context->trace_diag_capture_gen !=
                                s->trace_capture_gen) {
                                context->trace_diag_capture_gen =
                                    s->trace_capture_gen;
                                context->trace_diag_shader_budget = 24u;
                                context->trace_diag_texture_budget = 64u;
                            }
                            if (surface->trace_tex_stats_capture_gen !=
                                    s->trace_capture_gen &&
                                context->trace_diag_texture_budget > 0u &&
                                trace_image != NULL &&
                                trace_image->data != NULL) {
                                VMSVGA3DD3D9TextureMip0Stats stats;

                                surface->trace_tex_stats_capture_gen =
                                    s->trace_capture_gen;
                                context->trace_diag_texture_budget--;
                                if (vmsvga3d_d3d9_inspect_texture_mip0(
                                        surface->format,
                                        trace_image->size.width,
                                        trace_image->size.height,
                                        trace_image->pitch,
                                        trace_image->data,
                                        trace_image->data_size, &stats)) {
                                    y2kbox_diag_log_printf_guaranteed(
                                        "VMVGA-D3D9-TEXTURE-STATS sid=%u "
                                        "fmt=%u size=%ux%u sampled=%u "
                                        "nz_rgb=%u nz_alpha=%u full_alpha=%u "
                                        "alpha=%u..%u px0=0x%08x "
                                        "px_mid=0x%08x px_end=0x%08x\n",
                                        surface->sid, (uint32_t)surface->format,
                                        stats.width, stats.height,
                                        stats.sampled_pixels,
                                        stats.nonzero_rgb_pixels,
                                        stats.nonzero_alpha_pixels,
                                        stats.full_alpha_pixels,
                                        (uint32_t)stats.min_alpha,
                                        (uint32_t)stats.max_alpha,
                                        stats.sample_first, stats.sample_mid,
                                        stats.sample_last);
                                }
                            }
                        }
                    }
                }
                break;
            case VMSVGA3D_D3D9_TEXTURE_ACTION_STAGE_STATE:
                if (!vmsvga3d_dxvk_set_texture_stage_state(
                        s->dxvk, plan.stage, plan.state, plan.value)) {
                    VMVGA_TRACE_LOCAL_CACHED(
                        trace_3d,
                        "D3D9-TEXTURE stage=stage-state sampler=%u "
                        "d3d_state=%u value=0x%08x result=FAIL",
                        plan.stage, plan.state, plan.value);
                    return false;
                }
                break;
            case VMSVGA3D_D3D9_TEXTURE_ACTION_SAMPLER_STATE:
                if (!vmsvga3d_dxvk_set_sampler_state(
                        s->dxvk, plan.stage, plan.state, plan.value)) {
                    VMVGA_TRACE_LOCAL_CACHED(
                        trace_3d,
                        "D3D9-TEXTURE stage=sampler-state sampler=%u "
                        "d3d_state=%u value=0x%08x result=FAIL",
                        plan.stage, plan.state, plan.value);
                    return false;
                }
                break;
            default:
                break;
            }
        }

        if (stage < VMSVGA3D_D3D9_MAX_TEXTURE_STAGES) {
            bool idx_valid =
                context->texture_state[stage][SVGA3D_TS_TEXCOORDINDEX].valid;
            bool gen_valid =
                context->texture_state[stage][SVGA3D_TS_TEXCOORDGEN].valid;
            bool idx_dirty =
                full_replay ||
                (context->legacy_texture_state_dirty[stage] &
                 (UINT64_C(1) << SVGA3D_TS_TEXCOORDINDEX)) != 0;
            bool gen_dirty =
                full_replay ||
                (context->legacy_texture_state_dirty[stage] &
                 (UINT64_C(1) << SVGA3D_TS_TEXCOORDGEN)) != 0;

            if ((idx_valid && idx_dirty) || (gen_valid && gen_dirty)) {
                uint32_t texcoord_value =
                    idx_valid
                        ? context->texture_state[stage][SVGA3D_TS_TEXCOORDINDEX]
                              .value
                        : stage;

                if (gen_valid) {
                    texcoord_value =
                        (texcoord_value & ~D3D9_TCI_MASK) |
                        vmsvga3d_d3d9_texcoord_gen(
                            context->texture_state[stage][SVGA3D_TS_TEXCOORDGEN]
                                .value);
                }
                if (!vmsvga3d_dxvk_set_texture_stage_state(
                        s->dxvk, stage, D3D9_TSS_TEXCOORDINDEX,
                        texcoord_value)) {
                    VMVGA_TRACE_LOCAL_CACHED(
                        trace_3d,
                        "D3D9-TEXTURE stage=texcoord sampler=%u "
                        "value=0x%08x result=FAIL",
                        stage, texcoord_value);
                    return false;
                }
            }
        }
    }

    memset(context->legacy_texture_state_dirty, 0,
           sizeof(context->legacy_texture_state_dirty));
    context->legacy_pipeline_dirty &=
        ~VMSVGA3D_LEGACY_PIPELINE_DIRTY_TEXTURES;
    return true;
}

static void vmsvga3d_dxvk_trace_shader_bytecode(
    const char *label, const uint32_t *words, uint32_t count,
    uint32_t max_words)
{
    uint32_t limit = count < max_words ? count : max_words;
    uint32_t i;
    char buf[256];
    Y2KBoxLogBuf lb;

    for (i = 0; i < limit; i += 8u) {
        uint32_t j;
        uint32_t end = (i + 8u < limit) ? (i + 8u) : limit;

        y2k_lb_init(&lb, buf, sizeof(buf), true);
        y2k_lb_lit(&lb, "VMVGA-D3D9-SHADER ");
        y2k_lb_str(&lb, label);
        y2k_lb_ch(&lb, '[');
        y2k_lb_u32(&lb, i);
        y2k_lb_lit(&lb, "..");
        y2k_lb_u32(&lb, end - 1u);
        y2k_lb_lit(&lb, "]=");
        for (j = i; j < end; j++) {
            if (j != i) {
                y2k_lb_ch(&lb, ' ');
            }
            y2k_lb_lit(&lb, "0x");
            y2k_lb_hex8(&lb, words[j]);
        }
        y2k_lb_ch(&lb, '\n');
        y2k_lb_flush(&lb);
    }
    if (count > limit) {
        y2kbox_diag_log_printf_guaranteed(
            "VMVGA-D3D9-SHADER %s truncated=%u total=%u\n",
            label, count - limit, count);
    }
}

static uint32_t vmsvga3d_d3d9_ps_ok_count[4];

static void vmsvga3d_dxvk_record_ps_ok(uint32_t ver_token)
{
    uint32_t maj = (ver_token >> 8) & 0xffu;
    uint32_t min = ver_token & 0xffu;

    if (maj == 1u) {
        vmsvga3d_d3d9_ps_ok_count[0]++;
    } else if (maj == 2u && min == 0u) {
        vmsvga3d_d3d9_ps_ok_count[1]++;
    } else if (maj == 2u) {
        vmsvga3d_d3d9_ps_ok_count[2]++;
    } else if (maj >= 3u) {
        vmsvga3d_d3d9_ps_ok_count[3]++;
    }
}

static int32_t vmsvga3d_dxvk_probe_create_ps(VMSVGA3DDxvk *dxvk,
                                             const uint32_t *code)
{
    int32_t hr = -1;
    void *h = vmsvga3d_dxvk_shader_create_with_hr(
        dxvk, VMSVGA3D_D3D9_SHADER_STAGE_PIXEL, code, &hr);

    if (h != NULL) {
        vmsvga3d_dxvk_shader_destroy(h);
    }
    return hr;
}

static int32_t vmsvga3d_dxvk_probe_retag_ps(VMSVGA3DDxvk *dxvk,
                                            const uint32_t *src,
                                            uint32_t src_dwords,
                                            uint32_t new_ver,
                                            uint32_t *scratch,
                                            uint32_t scratch_cap)
{
    if (src == NULL || src_dwords < 2u || src_dwords > scratch_cap) {
        return -1;
    }
    memcpy(scratch, src, (size_t)src_dwords * sizeof(uint32_t));
    scratch[0] = new_ver;
    return vmsvga3d_dxvk_probe_create_ps(dxvk, scratch);
}

static void vmsvga3d_dxvk_trace_ps_probes(VMSVGA3DDxvk *dxvk, uint32_t cid,
                                          uint32_t shid,
                                          const uint32_t *raw_words,
                                          uint32_t raw_dwords,
                                          const uint32_t *norm_words,
                                          uint32_t norm_dwords)
{
    static bool env_logged;
    static uint32_t bisect_count;
    const uint32_t *use_words = (norm_words != NULL && norm_dwords >= 2u)
                                    ? norm_words
                                    : raw_words;
    uint32_t use_dwords = (norm_words != NULL && norm_dwords >= 2u)
                              ? norm_dwords
                              : raw_dwords;
    uint32_t scratch_cap;
    uint32_t *scratch;
    uint32_t inst_off[128];
    uint32_t inst_len[128];
    uint32_t n_inst = 0u;
    uint32_t dcl_end = 1u;
    uint32_t preamble_end = 1u;
    uint32_t pos = 1u;
    int32_t norm_2a, norm_2b, norm_30, raw_2a, raw_2b;
    int32_t hr_dcl_only, hr_preamble;
    int32_t first_fail_k = -1;
    uint32_t first_fail_tok = 0u;
    int32_t first_fail_hr = 0;
    char kmap[130];
    uint32_t k;

    if (!env_logged) {
        char lib_path[512];

        env_logged = true;
        if (!vmsvga3d_dxvk_d3d9_library_path(dxvk, lib_path,
                                             sizeof(lib_path))) {
            snprintf(lib_path, sizeof(lib_path), "unknown");
        }
        y2kbox_diag_log_printf_guaranteed(
            "VMVGA-D3D9-SHADER probe-env d3d9_lib=\"%s\" sw_vp=%u "
            "ok_ps=1x:%u,20:%u,2x:%u,30:%u\n",
            lib_path, (uint32_t)vmsvga3d_dxvk_d3d9_software_vp(dxvk),
            vmsvga3d_d3d9_ps_ok_count[0], vmsvga3d_d3d9_ps_ok_count[1],
            vmsvga3d_d3d9_ps_ok_count[2], vmsvga3d_d3d9_ps_ok_count[3]);
    }

    if (bisect_count >= 8u || use_words == NULL || use_dwords < 2u ||
        (use_words[0] & 0xffff0000u) != 0xffff0000u ||
        ((use_words[0] >> 8) & 0xffu) < 2u) {
        return;
    }
    bisect_count++;

    scratch_cap = (raw_dwords > norm_dwords ? raw_dwords : norm_dwords) + 16u;
    scratch = g_try_malloc((size_t)scratch_cap * sizeof(uint32_t));
    if (scratch == NULL) {
        return;
    }

    norm_2a = vmsvga3d_dxvk_probe_retag_ps(dxvk, use_words, use_dwords,
                                           0xffff0201u, scratch, scratch_cap);
    norm_2b = vmsvga3d_dxvk_probe_retag_ps(dxvk, use_words, use_dwords,
                                           0xffff0202u, scratch, scratch_cap);
    norm_30 = vmsvga3d_dxvk_probe_retag_ps(dxvk, use_words, use_dwords,
                                           0xffff0300u, scratch, scratch_cap);
    raw_2a = vmsvga3d_dxvk_probe_retag_ps(dxvk, raw_words, raw_dwords,
                                          0xffff0201u, scratch, scratch_cap);
    raw_2b = vmsvga3d_dxvk_probe_retag_ps(dxvk, raw_words, raw_dwords,
                                          0xffff0202u, scratch, scratch_cap);

    while (pos < use_dwords && use_words[pos] != 0x0000ffffu) {
        uint32_t tok = use_words[pos];
        uint32_t op = tok & 0xffffu;
        uint32_t ln = ((tok >> 24) & 0xfu) + 1u;

        if (pos + ln > use_dwords) {
            break;
        }
        if (op == 0x1fu) {
            if (preamble_end == pos) {
                preamble_end = pos + ln;
            }
            if (dcl_end == pos) {
                dcl_end = pos + ln;
            }
        } else if (op == 0x51u || op == 0x5bu || op == 0x5cu ||
                   (tok & 0xffffu) == 0xfffeu) {
            if (op == 0xfffeu) {
                ln = ((tok >> 16) & 0x7fffu) + 1u;
                if (pos + ln > use_dwords) {
                    break;
                }
            }
            if (preamble_end == pos) {
                preamble_end = pos + ln;
            }
        } else {
            if (n_inst < 128u) {
                inst_off[n_inst] = pos;
                inst_len[n_inst] = ln;
                n_inst++;
            }
        }
        pos += ln;
    }

    /* Test dcl-only + mov oC0, c0; end */
    hr_dcl_only = -1;
    if (dcl_end + 4u <= scratch_cap) {
        memcpy(scratch, use_words, (size_t)dcl_end * sizeof(uint32_t));
        scratch[dcl_end + 0u] = 0x02000001u;
        scratch[dcl_end + 1u] = 0x800f0800u;
        scratch[dcl_end + 2u] = 0xa0e40000u;
        scratch[dcl_end + 3u] = 0x0000ffffu;
        hr_dcl_only = vmsvga3d_dxvk_probe_create_ps(dxvk, scratch);
    }

    /* Test dcl+def preamble + mov oC0, c0; end */
    hr_preamble = -1;
    if (preamble_end + 4u <= scratch_cap) {
        memcpy(scratch, use_words, (size_t)preamble_end * sizeof(uint32_t));
        scratch[preamble_end + 0u] = 0x02000001u;
        scratch[preamble_end + 1u] = 0x800f0800u;
        scratch[preamble_end + 2u] = 0xa0e40000u;
        scratch[preamble_end + 3u] = 0x0000ffffu;
        hr_preamble = vmsvga3d_dxvk_probe_create_ps(dxvk, scratch);
    }

    /* Scan prefix lengths 1..n_inst (append mov oC0, c0; end) */
    for (k = 0u; k < n_inst; k++) {
        uint32_t end_pos = inst_off[k] + inst_len[k];
        int32_t hr = -1;

        if (end_pos + 4u <= scratch_cap) {
            memcpy(scratch, use_words, (size_t)end_pos * sizeof(uint32_t));
            scratch[end_pos + 0u] = 0x02000001u;
            scratch[end_pos + 1u] = 0x800f0800u;
            scratch[end_pos + 2u] = 0xa0e40000u;
            scratch[end_pos + 3u] = 0x0000ffffu;
            hr = vmsvga3d_dxvk_probe_create_ps(dxvk, scratch);
        }
        kmap[k] = (hr >= 0) ? 'P' : 'F';
        if (hr < 0 && first_fail_k < 0) {
            first_fail_k = (int32_t)k;
            first_fail_tok = use_words[inst_off[k]];
            first_fail_hr = hr;
        }
    }
    kmap[n_inst] = '\0';

    y2kbox_diag_log_printf_guaranteed(
        "VMVGA-D3D9-SHADER bisect-ver cid=%u shid=%u n_inst=%u "
        "n2a=0x%08x n2b=0x%08x n30=0x%08x r2a=0x%08x r2b=0x%08x "
        "dcl=0x%08x pre=0x%08x\n",
        cid, shid, n_inst, (uint32_t)norm_2a, (uint32_t)norm_2b,
        (uint32_t)norm_30, (uint32_t)raw_2a, (uint32_t)raw_2b,
        (uint32_t)hr_dcl_only, (uint32_t)hr_preamble);
    y2kbox_diag_log_printf_guaranteed(
        "VMVGA-D3D9-SHADER bisect-k cid=%u shid=%u fail_k=%d "
        "fail_tok=0x%08x fail_hr=0x%08x map=%s\n",
        cid, shid, first_fail_k, first_fail_tok, (uint32_t)first_fail_hr,
        kmap);

    g_free(scratch);
}

static bool vmsvga3d_dxvk_apply_context_shaders(
    struct vmsvga_state_s *s, VMSVGA3DContext *context, uint32_t cid,
    const SVGA3dVertexDecl *vertex_decls, uint32_t vertex_decl_count,
    bool trace, bool full_replay)
{
    uint32_t type_index;

    for (type_index = 0; type_index < SVGA3D_NUM_SHADERTYPE_PREDX;
         type_index++) {
        SVGA3dShaderType type =
            (SVGA3dShaderType)(SVGA3D_SHADERTYPE_MIN + type_index);
        VMSVGA3DD3D9ShaderStage stage = vmsvga3d_d3d9_shader_stage(type);
        uint32_t shid = context->bound_shader[type_index];
        uint32_t ctype;

        if (stage == VMSVGA3D_D3D9_SHADER_STAGE_INVALID) {
            return false;
        }

        if (full_replay ||
            (context->legacy_shader_dirty & (UINT32_C(1) << type_index)) != 0) {
            void *native_shader = NULL;

            if (shid != SVGA3D_INVALID_ID) {
                VMSVGA3DShader *shader;

                if (shid < SVGA3D_MAX_SHADERIDS &&
                    context->shader[type_index][shid] == NULL) {
                    (void)vmsvga3d_gb_shader_materialize(s, cid, shid, type);
                }

                if (shid >= SVGA3D_MAX_SHADERIDS ||
                    (shader = context->shader[type_index][shid]) == NULL ||
                    shader->bytecode == NULL || shader->bytecode_size == 0) {
                    if (trace) {
                        y2kbox_diag_log_printf_guaranteed(
                                "VMVGA-D3D9-SHADER missing cid=%u shid=%u "
                                "stage=%u\n",
                                cid, shid, (uint32_t)stage);
                    }
                    return false;
                }

                if (!trace) {
                    shader->d3d9_failure_traced = false;
                }

                if (shader->d3d9_native_shader == NULL) {
                    int32_t raw_hr = 0;
                    int32_t norm_hr = 0;
                    uint32_t src_dwords =
                        shader->bytecode_size / (uint32_t)sizeof(uint32_t);
                    uint32_t norm_dwords = 0;
                    bool norm_tried = false;
                    uint32_t *normalized = NULL;

                    shader->d3d9_native_shader =
                        vmsvga3d_dxvk_shader_create_with_hr(
                            s->dxvk, stage, shader->bytecode, &raw_hr);
                    shader->d3d9_raw_hr = raw_hr;
                    shader->d3d9_norm_hr = 0;
                    shader->d3d9_norm_dwords = 0u;
                    shader->d3d9_created_normalized = false;

                    if (shader->d3d9_native_shader == NULL &&
                        src_dwords >= 2u) {
                        uint32_t norm_cap = src_dwords + 128u;

                        normalized = g_try_malloc((size_t)norm_cap *
                                                  sizeof(uint32_t));
                        if (normalized != NULL &&
                            vmsvga3d_d3d9_normalize_legacy_shader_bytecode(
                                stage, shader->bytecode, src_dwords,
                                vertex_decls, vertex_decl_count, normalized,
                                norm_cap, &norm_dwords)) {
                            norm_tried = true;
                            shader->d3d9_native_shader =
                                vmsvga3d_dxvk_shader_create_with_hr(
                                    s->dxvk, stage, normalized, &norm_hr);
                            shader->d3d9_norm_hr = norm_hr;
                            shader->d3d9_norm_dwords = norm_dwords;
                            shader->d3d9_created_normalized =
                                (shader->d3d9_native_shader != NULL);
                            if (shader->d3d9_native_shader != NULL && trace) {
                                y2kbox_diag_log_printf_guaranteed(
                                        "VMVGA-D3D9-SHADER normalized cid=%u "
                                        "shid=%u stage=%u raw_hr=0x%08x "
                                        "src_dwords=%u dst_dwords=%u\n",
                                        cid, shid, (uint32_t)stage,
                                        (uint32_t)raw_hr, src_dwords,
                                        norm_dwords);
                            }
                        }
                    }

                    if (shader->d3d9_native_shader == NULL) {
                        if (trace && !shader->d3d9_failure_traced) {
                            uint32_t i;

                            shader->d3d9_failure_traced = true;
                            y2kbox_diag_log_printf_guaranteed(
                                    "VMVGA-D3D9-SHADER create-fail cid=%u "
                                    "shid=%u stage=%u raw_hr=0x%08x "
                                    "norm_tried=%u norm_hr=0x%08x "
                                    "src_dwords=%u norm_dwords=%u "
                                    "ver=0x%08x decls=%u\n",
                                    cid, shid, (uint32_t)stage,
                                    (uint32_t)raw_hr, (uint32_t)norm_tried,
                                    (uint32_t)norm_hr, src_dwords, norm_dwords,
                                    src_dwords != 0u ? shader->bytecode[0] : 0u,
                                    vertex_decl_count);
                            if (vertex_decls != NULL &&
                                vertex_decl_count != 0u) {
                                char decl_buf[1024];
                                Y2KBoxLogBuf lb;

                                y2k_lb_init(&lb, decl_buf, sizeof(decl_buf), true);
                                y2k_lb_lit(&lb, "VMVGA-D3D9-SHADER decls=");
                                for (i = 0; i < vertex_decl_count; i++) {
                                    if (i != 0u) {
                                        y2k_lb_ch(&lb, ' ');
                                    }
                                    y2k_lb_printf(
                                        &lb,
                                        "[%u:u=%u.%u t=%u m=%u off=%u str=%u]",
                                        i,
                                        (uint32_t)vertex_decls[i].identity.usage,
                                        vertex_decls[i].identity.usageIndex,
                                        (uint32_t)vertex_decls[i].identity.type,
                                        (uint32_t)vertex_decls[i].identity.method,
                                        vertex_decls[i].array.offset,
                                        vertex_decls[i].array.stride);
                                }
                                y2k_lb_ch(&lb, '\n');
                                y2k_lb_flush(&lb);
                            }
                            vmsvga3d_dxvk_trace_shader_bytecode(
                                "raw", shader->bytecode, src_dwords, 512u);
                            if (norm_tried && normalized != NULL &&
                                norm_dwords != 0u) {
                                vmsvga3d_dxvk_trace_shader_bytecode(
                                    "norm", normalized, norm_dwords, 512u);
                            }
                            if (stage == VMSVGA3D_D3D9_SHADER_STAGE_PIXEL) {
                                vmsvga3d_dxvk_trace_ps_probes(
                                    s->dxvk, cid, shid, shader->bytecode,
                                    src_dwords,
                                    norm_tried ? normalized : NULL,
                                    norm_tried ? norm_dwords : 0u);
                            }
                        }
                        g_free(normalized);
                        return false;
                    }
                    if (stage == VMSVGA3D_D3D9_SHADER_STAGE_PIXEL) {
                        vmsvga3d_dxvk_record_ps_ok(
                            src_dwords != 0u ? shader->bytecode[0] : 0u);
                    }
                    g_free(normalized);
                }
                native_shader = shader->d3d9_native_shader;
            }

            if (!vmsvga3d_dxvk_shader_bind(s->dxvk, stage, native_shader)) {
                if (trace) {
                    y2kbox_diag_log_printf_guaranteed(
                            "VMVGA-D3D9-SHADER bind-fail cid=%u shid=%u "
                            "stage=%u native=%p\n",
                            cid, shid, (uint32_t)stage, native_shader);
                }
                return false;
            }
        }

        for (ctype = SVGA3D_CONST_TYPE_MIN; ctype < SVGA3D_CONST_TYPE_MAX;
             ctype++) {
            VMSVGA3DShaderConstant *constants =
                vmsvga3d_shader_const_array(context, type_index,
                                            (SVGA3dShaderConstType)ctype);
            uint32_t limit =
                vmsvga3d_shader_const_limit((SVGA3dShaderConstType)ctype);
            VMSVGA3DD3D9ShaderConstTarget target =
                vmsvga3d_d3d9_shader_const_target(
                    type, (SVGA3dShaderConstType)ctype);
            uint64_t *dirty = NULL;
            uint32_t packed_values[SVGA3D_CONSTREG_MAX * 4u];
            uint32_t reg;

            if (constants == NULL || limit == 0 ||
                target == VMSVGA3D_D3D9_CONST_TARGET_INVALID) {
                return false;
            }

            /* D3D9 Pixel Shader 3.0 only exposes 224 float constant registers
             * (c0..c223).  GB context restores mark all 256 SVGA slots valid,
             * so clamping PS float uploads prevents SetPixelShaderConstantF
             * from failing with D3DERR_INVALIDCALL on full replay. */
            if (target == VMSVGA3D_D3D9_CONST_TARGET_PS_FLOAT &&
                limit > 224u) {
                limit = 224u;
            }

            switch (ctype) {
            case SVGA3D_CONST_TYPE_FLOAT:
                dirty = context->legacy_shader_float_dirty[type_index];
                break;
            case SVGA3D_CONST_TYPE_INT:
                dirty = context->legacy_shader_int_dirty[type_index];
                break;
            case SVGA3D_CONST_TYPE_BOOL:
                dirty = context->legacy_shader_bool_dirty[type_index];
                break;
            default:
                return false;
            }

            if (!full_replay) {
                uint32_t word_count = (limit + 63u) / 64u;
                uint64_t any_dirty = 0;
                uint32_t w;

                for (w = 0; w < word_count; w++) {
                    any_dirty |= dirty[w];
                }
                if (any_dirty == 0) {
                    continue;
                }
            }

            for (reg = 0; reg < limit;) {
                uint32_t run_start;
                uint32_t run_count = 0;

                if (full_replay) {
                    while (reg < limit && !constants[reg].valid) {
                        reg++;
                    }
                } else {
                    while (reg < limit) {
                        uint32_t w = reg / 64u;
                        uint32_t bit = reg % 64u;
                        uint64_t mask = dirty[w] >> bit;

                        if (mask == 0) {
                            reg = (w + 1u) * 64u;
                            continue;
                        }
                        reg += (uint32_t)ctz64(mask);
                        if (reg >= limit) {
                            break;
                        }
                        if (constants[reg].valid) {
                            break;
                        }
                        reg++;
                    }
                }
                if (reg >= limit) {
                    break;
                }

                run_start = reg;
                while (reg < limit && constants[reg].valid &&
                       (full_replay ||
                        (dirty[reg / 64u] &
                         (UINT64_C(1) << (reg % 64u))) != 0)) {
                    if (ctype == SVGA3D_CONST_TYPE_BOOL) {
                        packed_values[run_count] = constants[reg].values[0];
                    } else {
                        memcpy(&packed_values[run_count * 4u],
                               constants[reg].values,
                               sizeof(constants[reg].values));
                    }
                    run_count++;
                    reg++;
                }

                if (!vmsvga3d_dxvk_shader_constants(
                        s->dxvk, target, run_start, run_count, packed_values)) {
                    if (trace) {
                        y2kbox_diag_log_printf_guaranteed(
                                "VMVGA-D3D9-SHADER const-fail cid=%u stage=%u "
                                "target=%u reg=%u count=%u\n",
                                cid, (uint32_t)stage, (uint32_t)target,
                                run_start, run_count);
                    }
                    return false;
                }
            }
        }
    }

    context->legacy_shader_dirty = 0;
    memset(context->legacy_shader_float_dirty, 0,
           sizeof(context->legacy_shader_float_dirty));
    memset(context->legacy_shader_int_dirty, 0,
           sizeof(context->legacy_shader_int_dirty));
    memset(context->legacy_shader_bool_dirty, 0,
           sizeof(context->legacy_shader_bool_dirty));
    context->legacy_pipeline_dirty &=
        ~VMSVGA3D_LEGACY_PIPELINE_DIRTY_SHADERS;
    return true;
}

static uint32_t vmsvga3d_d3d9_primitive_vertex_count(uint32_t d3d_primitive,
                                                     uint32_t primitive_count)
{
    uint64_t count;

    if (primitive_count == 0) {
        return 0;
    }

    switch (d3d_primitive) {
    case D3D9_PT_POINTLIST:
        count = primitive_count;
        break;
    case D3D9_PT_LINELIST:
        count = (uint64_t)primitive_count * 2u;
        break;
    case D3D9_PT_LINESTRIP:
        count = (uint64_t)primitive_count + 1u;
        break;
    case D3D9_PT_TRIANGLELIST:
        count = (uint64_t)primitive_count * 3u;
        break;
    case D3D9_PT_TRIANGLESTRIP:
    case D3D9_PT_TRIANGLEFAN:
        count = (uint64_t)primitive_count + 2u;
        break;
    default:
        return 0;
    }

    return count <= UINT32_MAX ? (uint32_t)count : 0u;
}

static bool vmsvga3d_d3d9_scan_index_bounds(const void *data,
                                            uint32_t data_size,
                                            uint32_t index_width,
                                            uint32_t start_index,
                                            uint32_t index_count,
                                            uint32_t *min_index_out,
                                            uint32_t *max_index_out)
{
    uint64_t byte_offset;
    uint64_t byte_size;
    const uint8_t *bytes;
    uint32_t min_idx = UINT32_MAX;
    uint32_t max_idx = 0;
    uint32_t i;

    if (data == NULL || min_index_out == NULL || max_index_out == NULL ||
        index_count == 0 || index_count > 65536u ||
        (index_width != sizeof(uint16_t) && index_width != sizeof(uint32_t))) {
        return false;
    }

    byte_offset = (uint64_t)start_index * index_width;
    byte_size = (uint64_t)index_count * index_width;
    if (byte_offset > data_size || byte_size > data_size - byte_offset) {
        return false;
    }

    bytes = (const uint8_t *)data + byte_offset;
    if (index_width == sizeof(uint16_t)) {
        for (i = 0; i < index_count; i++) {
            uint32_t idx = (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8);
            if (idx < min_idx) {
                min_idx = idx;
            }
            if (idx > max_idx) {
                max_idx = idx;
            }
            bytes += 2;
        }
    } else {
        for (i = 0; i < index_count; i++) {
            uint32_t idx = (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) |
                           ((uint32_t)bytes[2] << 16) |
                           ((uint32_t)bytes[3] << 24);
            if (idx < min_idx) {
                min_idx = idx;
            }
            if (idx > max_idx) {
                max_idx = idx;
            }
            bytes += 4;
        }
    }

    *min_index_out = min_idx;
    *max_index_out = max_idx;
    return true;
}

typedef struct VMSVGA3DD3D9VertexBounds {
    float min[4];
    float max[4];
    uint32_t samples;
    uint32_t components;
    bool valid;
} VMSVGA3DD3D9VertexBounds;

static bool vmsvga3d_d3d9_decode_float_element(
    const uint8_t *data, uint32_t decl_type, float values[4],
    uint32_t *component_count)
{
    uint32_t count;
    uint32_t i;

    switch (decl_type) {
    case 0: count = 1; break; /* FLOAT1 */
    case 1: count = 2; break; /* FLOAT2 */
    case 2: count = 3; break; /* FLOAT3 */
    case 3: count = 4; break; /* FLOAT4 */
    default:
        return false;
    }

    for (i = 0; i < count; i++) {
        const uint8_t *component = data + i * sizeof(float);
        uint32_t bits = (uint32_t)component[0] |
                        ((uint32_t)component[1] << 8) |
                        ((uint32_t)component[2] << 16) |
                        ((uint32_t)component[3] << 24);
        memcpy(&values[i], &bits, sizeof(bits));
        if (!isfinite(values[i])) {
            return false;
        }
    }
    *component_count = count;
    return true;
}

static bool vmsvga3d_d3d9_vertex_element_values(
    VMSVGA3DSurface *const *stream_surfaces,
    const VMSVGA3DD3D9VertexStream *streams,
    const VMSVGA3DD3D9VertexElement *element,
    uint32_t vertex_index, float values[4], uint32_t *component_count)
{
    VMSVGA3DSurface *surface;
    uint64_t offset;

    if (element->stream >= SVGA3D_MAX_VERTEX_ARRAYS ||
        streams[element->stream].stride == 0) {
        return false;
    }
    surface = stream_surfaces[element->stream];
    if (surface == NULL || surface->mip_count != 1 ||
        surface->mips == NULL || surface->mips[0].data == NULL) {
        return false;
    }

    offset = (uint64_t)streams[element->stream].source_offset +
             (uint64_t)vertex_index * streams[element->stream].stride +
             element->offset;
    if (offset > surface->mips[0].data_size ||
        vmsvga3d_d3d9_decl_type_size(element->type) >
            surface->mips[0].data_size - offset) {
        return false;
    }

    return vmsvga3d_d3d9_decode_float_element(
        (const uint8_t *)surface->mips[0].data + offset,
        element->type, values, component_count);
}

static void vmsvga3d_d3d9_bounds_add(
    VMSVGA3DD3D9VertexBounds *bounds, const float values[4],
    uint32_t component_count)
{
    uint32_t i;

    if (!bounds->valid) {
        for (i = 0; i < component_count; i++) {
            bounds->min[i] = values[i];
            bounds->max[i] = values[i];
        }
        bounds->valid = true;
        bounds->components = component_count;
    } else {
        for (i = 0; i < component_count; i++) {
            bounds->min[i] = MIN(bounds->min[i], values[i]);
            bounds->max[i] = MAX(bounds->max[i], values[i]);
        }
    }
    bounds->samples++;
}

typedef struct VMSVGA3DD3D9GeomAttrDesc {
    const uint8_t *base;
    uint32_t stride;
    uint32_t decl_type;   /* 1=FLOAT2, 2=FLOAT3, 3=FLOAT4 */
    uint32_t components;  /* 2, 3, or 4 */
    uint32_t max_vertex;  /* highest vertex index guaranteed in-bounds */
    bool valid;
} VMSVGA3DD3D9GeomAttrDesc;

static bool vmsvga3d_d3d9_geom_attr_prepare(
    VMSVGA3DSurface *const *stream_surfaces,
    const VMSVGA3DD3D9VertexStream *streams,
    const VMSVGA3DD3D9VertexElement *element,
    VMSVGA3DD3D9GeomAttrDesc *out)
{
    VMSVGA3DSurface *surface;
    uint32_t elem_size;
    uint64_t base_off;
    uint64_t avail;

    memset(out, 0, sizeof(*out));
    if (element->stream >= SVGA3D_MAX_VERTEX_ARRAYS ||
        streams[element->stream].stride == 0) {
        return false;
    }
    /* Only FLOAT2 (1), FLOAT3 (2), FLOAT4 (3) satisfy components >= 2. */
    if (element->type < 1u || element->type > 3u) {
        return false;
    }
    surface = stream_surfaces[element->stream];
    if (surface == NULL || surface->mip_count != 1 ||
        surface->mips == NULL || surface->mips[0].data == NULL) {
        return false;
    }
    elem_size = vmsvga3d_d3d9_decl_type_size(element->type);
    base_off = (uint64_t)streams[element->stream].source_offset +
               (uint64_t)element->offset;
    if (base_off > surface->mips[0].data_size ||
        elem_size > surface->mips[0].data_size - base_off) {
        return false;
    }
    avail = (surface->mips[0].data_size - base_off) - elem_size;
    out->base = (const uint8_t *)surface->mips[0].data + base_off;
    out->stride = streams[element->stream].stride;
    out->decl_type = element->type;
    out->components = element->type + 1u;
    {
        uint64_t mv = avail / out->stride;
        out->max_vertex = mv > UINT32_MAX ? UINT32_MAX : (uint32_t)mv;
    }
    out->valid = true;
    return true;
}

#if defined(__SSE2__) && defined(__x86_64__)
static inline __m128 vmsvga3d_d3d9_load_float_vec_sse2(
    const uint8_t *p, uint32_t decl_type)
{
    if (decl_type == 1u) {
        uint64_t raw;
        memcpy(&raw, p, sizeof(raw));
        return _mm_castsi128_ps(_mm_cvtsi64_si128((int64_t)raw));
    }
    if (decl_type == 2u) {
        uint64_t xy;
        uint32_t z;
        __m128 lo, hi;
        memcpy(&xy, p, sizeof(xy));
        memcpy(&z, p + sizeof(xy), sizeof(z));
        lo = _mm_castsi128_ps(_mm_cvtsi64_si128((int64_t)xy));
        hi = _mm_castsi128_ps(_mm_cvtsi32_si128((int)z));
        return _mm_movelh_ps(lo, hi);
    }
    {
        float f[4];
        memcpy(f, p, sizeof(f));
        return _mm_loadu_ps(f);
    }
}
#endif

static bool vmsvga3d_d3d9_decode_geometry_bounds_slow(
    VMSVGA3DSurface *const *stream_surfaces,
    const VMSVGA3DD3D9VertexStream *streams,
    const VMSVGA3DD3D9VertexElement *elements,
    int position_element, int uv_element,
    const VMSVGA3DD3D9DrawRangePlan *plan,
    uint32_t index_width, uint32_t start_index, uint32_t vertex_count,
    VMSVGA3DSurface *index_surface,
    VMSVGA3DD3D9VertexBounds *position, VMSVGA3DD3D9VertexBounds *uv,
    const char **reason)
{
    uint32_t i;

    memset(position, 0, sizeof(*position));
    memset(uv, 0, sizeof(*uv));

    for (i = 0; i < vertex_count; i++) {
        uint32_t vertex_index;

        if (plan->action == VMSVGA3D_D3D9_DRAW_ACTION_INDEXED) {
            uint64_t byte_offset = (uint64_t)(start_index + i) * index_width;
            const uint8_t *entry;
            uint32_t raw_index;
            int64_t signed_vertex;

            if (byte_offset > index_surface->mips[0].data_size ||
                index_width > index_surface->mips[0].data_size - byte_offset) {
                *reason = "index-read-out-of-range";
                return false;
            }
            entry = (const uint8_t *)index_surface->mips[0].data + byte_offset;
            if (index_width == 2) {
                raw_index = (uint32_t)entry[0] | ((uint32_t)entry[1] << 8);
            } else {
                raw_index = (uint32_t)entry[0] | ((uint32_t)entry[1] << 8) |
                            ((uint32_t)entry[2] << 16) |
                            ((uint32_t)entry[3] << 24);
            }
            if (raw_index < plan->indexed.min_vertex_index ||
                raw_index - plan->indexed.min_vertex_index >=
                    plan->indexed.num_vertices) {
                *reason = "index-outside-declared-vertex-range";
                return false;
            }
            signed_vertex = (int64_t)plan->indexed.base_vertex_index +
                            (int64_t)raw_index;
            if (signed_vertex < 0 || signed_vertex > UINT32_MAX) {
                *reason = "indexed-vertex-overflow";
                return false;
            }
            vertex_index = (uint32_t)signed_vertex;
        } else {
            if (plan->start_vertex > UINT32_MAX - i) {
                *reason = "nonindexed-vertex-overflow";
                return false;
            }
            vertex_index = plan->start_vertex + i;
        }

        if (position_element >= 0) {
            float values[4];
            uint32_t components = 0;

            if (vmsvga3d_d3d9_vertex_element_values(
                    stream_surfaces, streams, &elements[position_element],
                    vertex_index, values, &components) &&
                components >= 2) {
                vmsvga3d_d3d9_bounds_add(position, values, components);
            }
        }
        if (uv_element >= 0) {
            float values[4];
            uint32_t components = 0;

            if (vmsvga3d_d3d9_vertex_element_values(
                    stream_surfaces, streams, &elements[uv_element],
                    vertex_index, values, &components) &&
                components >= 2) {
                vmsvga3d_d3d9_bounds_add(uv, values, components);
            }
        }
    }

    if (!position->valid && !uv->valid) {
        *reason = "vertex-decode-failed";
        return false;
    }

    *reason = "ok";
    return true;
}

static bool vmsvga3d_d3d9_decode_geometry_bounds(
    VMSVGA3DSurface *const *stream_surfaces,
    const VMSVGA3DD3D9VertexStream *streams,
    const VMSVGA3DD3D9VertexElement *elements,
    const SVGA3dVertexDecl *decls, uint32_t decl_count,
    const VMSVGA3DD3D9DrawRangePlan *plan,
    const SVGA3dPrimitiveRange *range, VMSVGA3DSurface *index_surface,
    uint32_t stream_count, VMSVGA3DD3D9VertexBounds *position,
    VMSVGA3DD3D9VertexBounds *uv, const char **reason)
{
    int position_element = -1;
    int uv_element = -1;
    uint32_t vertex_count;
    uint32_t i;
    uint32_t index_width = range->indexWidth;
    uint32_t start_index = plan->action == VMSVGA3D_D3D9_DRAW_ACTION_INDEXED
                               ? plan->indexed.start_index : 0;
    VMSVGA3DD3D9GeomAttrDesc pos_desc;
    VMSVGA3DD3D9GeomAttrDesc uv_desc;
    bool pos_fast = false;
    bool uv_fast = false;
    bool range_guaranteed_in_bounds = false;

    memset(position, 0, sizeof(*position));
    memset(uv, 0, sizeof(*uv));
    *reason = "no-position-or-texcoord-declaration";

    for (i = 0; i < decl_count; i++) {
        if (position_element < 0 &&
            (decls[i].identity.usage == SVGA3D_DECLUSAGE_POSITION ||
             decls[i].identity.usage == SVGA3D_DECLUSAGE_POSITIONT)) {
            position_element = (int)i;
        }
        if (uv_element < 0 &&
            decls[i].identity.usage == SVGA3D_DECLUSAGE_TEXCOORD &&
            decls[i].identity.usageIndex == 0) {
            uv_element = (int)i;
        }
    }
    if (position_element < 0 && uv_element < 0) {
        return false;
    }

    for (i = 0; i < stream_count; i++) {
        if (streams[i].frequency != 1u) {
            *reason = "instanced-draw-unsupported";
            return false;
        }
    }

    if (plan->action == VMSVGA3D_D3D9_DRAW_ACTION_INDEXED) {
        if (index_surface == NULL || index_surface->mip_count != 1 ||
            index_surface->mips == NULL ||
            index_surface->mips[0].data == NULL) {
            *reason = "index-buffer-missing";
            return false;
        }
        if (index_width != 2 && index_width != 4) {
            *reason = "unsupported-index-width";
            return false;
        }
        vertex_count = vmsvga3d_d3d9_primitive_vertex_count(
            plan->primitive_type, plan->indexed.primitive_count);
        if (vertex_count == 0) {
            *reason = "zero-indexed-vertices";
            return false;
        }
        if ((uint64_t)start_index + vertex_count >
            index_surface->mips[0].data_size / index_width) {
            *reason = "index-range-out-of-bounds";
            return false;
        }
    } else {
        vertex_count = vmsvga3d_d3d9_primitive_vertex_count(
            plan->primitive_type, plan->primitive_count);
        if (vertex_count == 0) {
            *reason = "zero-nonindexed-vertices";
            return false;
        }
    }

    if (vertex_count > 65536u) {
        *reason = "vertex-count-limit";
        return false;
    }

    memset(&pos_desc, 0, sizeof(pos_desc));
    memset(&uv_desc, 0, sizeof(uv_desc));
    if (position_element >= 0) {
        pos_fast = vmsvga3d_d3d9_geom_attr_prepare(
            stream_surfaces, streams, &elements[position_element], &pos_desc);
    }
    if (uv_element >= 0) {
        uv_fast = vmsvga3d_d3d9_geom_attr_prepare(
            stream_surfaces, streams, &elements[uv_element], &uv_desc);
    }

    if (!pos_fast && !uv_fast) {
        return vmsvga3d_d3d9_decode_geometry_bounds_slow(
            stream_surfaces, streams, elements, position_element, uv_element,
            plan, index_width, start_index, vertex_count, index_surface,
            position, uv, reason);
    }

    if (plan->action == VMSVGA3D_D3D9_DRAW_ACTION_INDEXED) {
        if (plan->indexed.num_vertices == 0) {
            range_guaranteed_in_bounds = false;
        } else {
            int64_t min_eff = (int64_t)plan->indexed.base_vertex_index +
                              (int64_t)plan->indexed.min_vertex_index;
            int64_t max_eff = min_eff + (int64_t)(plan->indexed.num_vertices - 1u);
            if (min_eff >= 0 && max_eff <= UINT32_MAX &&
                (!pos_fast || (uint64_t)max_eff <= pos_desc.max_vertex) &&
                (!uv_fast || (uint64_t)max_eff <= uv_desc.max_vertex)) {
                range_guaranteed_in_bounds = true;
            }
        }
    } else {
        if (plan->start_vertex <= UINT32_MAX - (vertex_count - 1u)) {
            uint32_t max_v = plan->start_vertex + (vertex_count - 1u);
            if ((!pos_fast || max_v <= pos_desc.max_vertex) &&
                (!uv_fast || max_v <= uv_desc.max_vertex)) {
                range_guaranteed_in_bounds = true;
            }
        }
    }

#if defined(__SSE2__) && defined(__x86_64__)
    if (range_guaranteed_in_bounds) {
        __m128 pos_min = _mm_setzero_ps();
        __m128 pos_max = _mm_setzero_ps();
        __m128 uv_min = _mm_setzero_ps();
        __m128 uv_max = _mm_setzero_ps();
        const __m128 abs_mask = _mm_castsi128_ps(_mm_set1_epi32(0x7fffffff));
        const __m128 inf_vec = _mm_castsi128_ps(_mm_set1_epi32(0x7f800000));
        __m128 nonfinite_acc = _mm_setzero_ps();
        bool pos_init = false;
        bool uv_init = false;

        if (plan->action == VMSVGA3D_D3D9_DRAW_ACTION_INDEXED) {
            const uint8_t *ib = (const uint8_t *)index_surface->mips[0].data +
                                (size_t)start_index * index_width;
            uint32_t min_vi = plan->indexed.min_vertex_index;
            uint32_t num_vi = plan->indexed.num_vertices;
            int64_t base_vi = (int64_t)plan->indexed.base_vertex_index;

            for (i = 0; i < vertex_count; i++) {
                uint32_t raw_idx;
                uint32_t v_idx;

                if (index_width == 2u) {
                    uint16_t raw16;
                    memcpy(&raw16, ib + (size_t)i * 2u, sizeof(raw16));
                    raw_idx = raw16;
                } else {
                    memcpy(&raw_idx, ib + (size_t)i * 4u, sizeof(raw_idx));
                }
                if (unlikely(raw_idx < min_vi || raw_idx - min_vi >= num_vi)) {
                    *reason = "index-outside-declared-vertex-range";
                    return false;
                }
                v_idx = (uint32_t)(base_vi + (int64_t)raw_idx);

                if (pos_fast) {
                    __m128 v = vmsvga3d_d3d9_load_float_vec_sse2(
                        pos_desc.base + (size_t)v_idx * pos_desc.stride,
                        pos_desc.decl_type);
                    nonfinite_acc = _mm_or_ps(
                        nonfinite_acc,
                        _mm_cmpge_ps(_mm_and_ps(v, abs_mask), inf_vec));
                    if (pos_init) {
                        pos_min = _mm_min_ps(pos_min, v);
                        pos_max = _mm_max_ps(pos_max, v);
                    } else {
                        pos_min = v;
                        pos_max = v;
                        pos_init = true;
                    }
                }
                if (uv_fast) {
                    __m128 v = vmsvga3d_d3d9_load_float_vec_sse2(
                        uv_desc.base + (size_t)v_idx * uv_desc.stride,
                        uv_desc.decl_type);
                    nonfinite_acc = _mm_or_ps(
                        nonfinite_acc,
                        _mm_cmpge_ps(_mm_and_ps(v, abs_mask), inf_vec));
                    if (uv_init) {
                        uv_min = _mm_min_ps(uv_min, v);
                        uv_max = _mm_max_ps(uv_max, v);
                    } else {
                        uv_min = v;
                        uv_max = v;
                        uv_init = true;
                    }
                }
            }
        } else {
            const uint8_t *pos_p = pos_fast
                ? pos_desc.base + (size_t)plan->start_vertex * pos_desc.stride
                : NULL;
            const uint8_t *uv_p = uv_fast
                ? uv_desc.base + (size_t)plan->start_vertex * uv_desc.stride
                : NULL;

            for (i = 0; i < vertex_count; i++) {
                if (pos_fast) {
                    __m128 v = vmsvga3d_d3d9_load_float_vec_sse2(
                        pos_p, pos_desc.decl_type);
                    pos_p += pos_desc.stride;
                    nonfinite_acc = _mm_or_ps(
                        nonfinite_acc,
                        _mm_cmpge_ps(_mm_and_ps(v, abs_mask), inf_vec));
                    if (pos_init) {
                        pos_min = _mm_min_ps(pos_min, v);
                        pos_max = _mm_max_ps(pos_max, v);
                    } else {
                        pos_min = v;
                        pos_max = v;
                        pos_init = true;
                    }
                }
                if (uv_fast) {
                    __m128 v = vmsvga3d_d3d9_load_float_vec_sse2(
                        uv_p, uv_desc.decl_type);
                    uv_p += uv_desc.stride;
                    nonfinite_acc = _mm_or_ps(
                        nonfinite_acc,
                        _mm_cmpge_ps(_mm_and_ps(v, abs_mask), inf_vec));
                    if (uv_init) {
                        uv_min = _mm_min_ps(uv_min, v);
                        uv_max = _mm_max_ps(uv_max, v);
                    } else {
                        uv_min = v;
                        uv_max = v;
                        uv_init = true;
                    }
                }
            }
        }

        if (unlikely(_mm_movemask_ps(nonfinite_acc) != 0)) {
            return vmsvga3d_d3d9_decode_geometry_bounds_slow(
                stream_surfaces, streams, elements, position_element, uv_element,
                plan, index_width, start_index, vertex_count, index_surface,
                position, uv, reason);
        }

        if (pos_fast && pos_init) {
            float pmin[4], pmax[4];
            _mm_storeu_ps(pmin, pos_min);
            _mm_storeu_ps(pmax, pos_max);
            for (i = 0; i < pos_desc.components; i++) {
                position->min[i] = pmin[i];
                position->max[i] = pmax[i];
            }
            position->components = pos_desc.components;
            position->samples = vertex_count;
            position->valid = true;
        }
        if (uv_fast && uv_init) {
            float umin[4], umax[4];
            _mm_storeu_ps(umin, uv_min);
            _mm_storeu_ps(umax, uv_max);
            for (i = 0; i < uv_desc.components; i++) {
                uv->min[i] = umin[i];
                uv->max[i] = umax[i];
            }
            uv->components = uv_desc.components;
            uv->samples = vertex_count;
            uv->valid = true;
        }

        if (!position->valid && !uv->valid) {
            *reason = "vertex-decode-failed";
            return false;
        }
        *reason = "ok";
        return true;
    }
#endif

    return vmsvga3d_d3d9_decode_geometry_bounds_slow(
        stream_surfaces, streams, elements, position_element, uv_element,
        plan, index_width, start_index, vertex_count, index_surface,
        position, uv, reason);
}

static void vmsvga3d_d3d9_mark_streams_inflight(
    VMSVGA3DSurface *const *stream_surfaces,
    const VMSVGA3DD3D9VertexStream *streams,
    const uint32_t *stream_elem_end,
    const bool *stream_exact,
    uint32_t stream_count,
    bool range_exact,
    uint32_t min_vertex,
    uint32_t max_vertex)
{
    uint32_t k;

    for (k = 0; k < stream_count; k++) {
        VMSVGA3DDxvkSurface *dxvk_surface = stream_surfaces[k]->dxvk_surface;
        uint64_t start;
        uint64_t end;

        if (!range_exact || !stream_exact[k]) {
            vmsvga3d_dxvk_surface_mark_buffer_drawn_all(dxvk_surface);
            continue;
        }

        start = (uint64_t)streams[k].source_offset +
                (uint64_t)min_vertex * streams[k].stride;
        end = (uint64_t)streams[k].source_offset +
              (uint64_t)max_vertex * streams[k].stride +
              (uint64_t)stream_elem_end[k];
        if (start > UINT32_MAX || end > UINT32_MAX || end <= start) {
            vmsvga3d_dxvk_surface_mark_buffer_drawn_all(dxvk_surface);
            continue;
        }
        vmsvga3d_dxvk_surface_mark_buffer_drawn_range(
            dxvk_surface, (uint32_t)start, (uint32_t)(end - start));
    }
}

typedef struct VMSVGA3DD3D9RangeIdxBounds {
    bool scanned;
    bool ok;
    uint32_t min_idx;
    uint32_t max_idx;
} VMSVGA3DD3D9RangeIdxBounds;

static bool vmsvga3d_d3d9_compute_stream_byte_bounds(
    struct vmsvga_state_s *s, const SVGA3dVertexDecl *vb0_decl,
    const VMSVGA3DSurface *surface, const VMSVGA3DD3D9VertexStream *stream,
    uint32_t elem_end, uint32_t range_count, const SVGA3dPrimitiveRange *ranges,
    bool range_plans_cached, bool range_plans_valid,
    const VMSVGA3DD3D9DrawRangePlan *range_plans,
    VMSVGA3DD3D9RangeIdxBounds *range_idx_bounds,
    uint32_t *min_needed_out, uint32_t *max_needed_out)
{
    uint32_t vb0_bytes;
    uint64_t min_needed = UINT64_MAX;
    uint64_t max_needed = 0;
    uint32_t r;

    if (range_count == 0 || (range_plans_cached && !range_plans_valid) ||
        surface->storage_bytes > UINT32_MAX ||
        vb0_decl->array.surfaceId >= SVGA3D_MAX_SURFACE_IDS ||
        s->svga3d->surfaces[vb0_decl->array.surfaceId] == NULL ||
        s->svga3d->surfaces[vb0_decl->array.surfaceId]->storage_bytes >
            UINT32_MAX) {
        return false;
    }

    vb0_bytes = (uint32_t)s->svga3d->surfaces[vb0_decl->array.surfaceId]
                    ->storage_bytes;

    for (r = 0; r < range_count; r++) {
        VMSVGA3DD3D9DrawRangePlan rplan_local;
        const VMSVGA3DD3D9DrawRangePlan *rplan;
        uint32_t min_v = 0;
        uint32_t max_v = 0;
        uint64_t start_bytes;
        uint64_t end_bytes;

        if (range_plans_cached) {
            rplan = &range_plans[r];
        } else {
            if (!vmsvga3d_d3d9_draw_range_plan(vb0_decl, &ranges[r], vb0_bytes,
                                               &rplan_local)) {
                return false;
            }
            rplan = &rplan_local;
        }
        if (rplan->action == VMSVGA3D_D3D9_DRAW_ACTION_NONINDEXED) {
            uint32_t vcount = vmsvga3d_d3d9_primitive_vertex_count(
                rplan->primitive_type, rplan->primitive_count);

            if (vcount == 0 ||
                rplan->start_vertex > UINT32_MAX - (vcount - 1u)) {
                return false;
            }
            min_v = rplan->start_vertex;
            max_v = rplan->start_vertex + vcount - 1u;
        } else {
            uint32_t icount = vmsvga3d_d3d9_primitive_vertex_count(
                rplan->primitive_type, rplan->indexed.primitive_count);
            uint32_t min_idx = 0;
            uint32_t max_idx = 0;
            int64_t signed_min;
            int64_t signed_max;

            if (icount == 0 || icount > 4096u ||
                rplan->index_surface_id >= SVGA3D_MAX_SURFACE_IDS) {
                return false;
            }
            if (range_plans_cached && range_idx_bounds[r].scanned) {
                if (!range_idx_bounds[r].ok) {
                    return false;
                }
                min_idx = range_idx_bounds[r].min_idx;
                max_idx = range_idx_bounds[r].max_idx;
            } else {
                VMSVGA3DSurface *idx_surf =
                    s->svga3d->surfaces[rplan->index_surface_id];
                bool scan_ok =
                    idx_surf != NULL && idx_surf->mip_count == 1 &&
                    idx_surf->mips != NULL &&
                    idx_surf->mips[0].data != NULL &&
                    vmsvga3d_d3d9_scan_index_bounds(
                        idx_surf->mips[0].data, idx_surf->mips[0].data_size,
                        ranges[r].indexWidth, rplan->indexed.start_index,
                        icount, &min_idx, &max_idx);

                if (range_plans_cached &&
                    !(idx_surf != NULL && idx_surf->dxvk_surface != NULL &&
                      vmsvga3d_dxvk_d3d11_surface_resident(
                          idx_surf->dxvk_surface))) {
                    range_idx_bounds[r].scanned = true;
                    range_idx_bounds[r].ok = scan_ok;
                    range_idx_bounds[r].min_idx = min_idx;
                    range_idx_bounds[r].max_idx = max_idx;
                }
                if (!scan_ok) {
                    return false;
                }
            }
            if (vmsvga3d_dxvk_d3d9_software_vp(s->dxvk)) {
                if (rplan->indexed.num_vertices == 0 ||
                    rplan->indexed.min_vertex_index >
                        UINT32_MAX - (rplan->indexed.num_vertices - 1u)) {
                    return false;
                }
                if (rplan->indexed.min_vertex_index < min_idx) {
                    min_idx = rplan->indexed.min_vertex_index;
                }
                if (rplan->indexed.min_vertex_index +
                        rplan->indexed.num_vertices - 1u > max_idx) {
                    max_idx = rplan->indexed.min_vertex_index +
                              rplan->indexed.num_vertices - 1u;
                }
            }
            signed_min = (int64_t)rplan->indexed.base_vertex_index +
                         (int64_t)min_idx;
            signed_max = (int64_t)rplan->indexed.base_vertex_index +
                         (int64_t)max_idx;
            if (signed_min < 0 || signed_max < 0 || signed_max > UINT32_MAX) {
                return false;
            }
            min_v = (uint32_t)signed_min;
            max_v = (uint32_t)signed_max;
        }

        start_bytes = (uint64_t)stream->source_offset +
                      (uint64_t)min_v * stream->stride;
        end_bytes = (uint64_t)stream->source_offset +
                    (uint64_t)max_v * stream->stride + elem_end;
        if (start_bytes > surface->storage_bytes) {
            start_bytes = surface->storage_bytes;
        }
        if (end_bytes > surface->storage_bytes) {
            end_bytes = surface->storage_bytes;
        }
        if (start_bytes < min_needed) {
            min_needed = start_bytes;
        }
        if (end_bytes > max_needed) {
            max_needed = end_bytes;
        }
    }

    if (min_needed > max_needed || max_needed == 0) {
        return false;
    }
    *min_needed_out = (uint32_t)min_needed;
    *max_needed_out = (uint32_t)max_needed;
    return true;
}

static void vmsvga3d_dxvk_trace_vs_draw_diag(
    struct vmsvga_state_s *s, VMSVGA3DContext *context, uint32_t cid,
    const VMSVGA3DShader *shader, const SVGA3dVertexDecl *vertex_decls,
    uint32_t vertex_decl_count, const VMSVGA3DD3D9VertexElement *elements,
    const VMSVGA3DD3D9VertexStream *streams,
    VMSVGA3DSurface *const *stream_surfaces, uint32_t stream_count,
    const VMSVGA3DD3D9DrawRangePlan *plan, const SVGA3dPrimitiveRange *range,
    const VMSVGA3DSurface *index_surface)
{
    uint64_t seq = vmsvga_trace_event_sequence(s);
    uint32_t src_dwords = shader->bytecode_size / (uint32_t)sizeof(uint32_t);
    const VMSVGA3DShaderConstant *vs_consts = context->shader_float[0];
    uint32_t valid_consts = 0u;
    uint32_t nonzero_consts = 0u;
    uint32_t reg;
    uint32_t printed = 0u;

    y2kbox_diag_log_printf_guaranteed(
        "VMVGA-D3D9-SHADER-DIAG seq=%llu cid=%u shid=%u ver=0x%08x "
        "src_dwords=%u normalized=%u raw_hr=0x%08x norm_hr=0x%08x "
        "norm_dwords=%u last_vs_const=%u+%u\n",
        (unsigned long long)seq, cid, shader->shid,
        src_dwords != 0u ? shader->bytecode[0] : 0u, src_dwords,
        shader->d3d9_created_normalized ? 1u : 0u,
        (uint32_t)shader->d3d9_raw_hr, (uint32_t)shader->d3d9_norm_hr,
        shader->d3d9_norm_dwords, context->trace_last_vs_const_reg,
        context->trace_last_vs_const_count);
    {
        uint32_t face;
        uint32_t valid_mats = 0u;
        uint32_t light;
        uint32_t enabled_lights = 0u;

        for (face = 0u; face < SVGA3D_FACE_MAX; face++) {
            if (context->material[face].valid) {
                valid_mats++;
            }
        }
        if (valid_mats == 0u) {
            y2kbox_diag_log_printf_guaranteed(
                "VMVGA-D3D9-MATERIAL-STATE seq=%llu cid=%u shid=%u valid=0\n",
                (unsigned long long)seq, cid, shader->shid);
        } else {
            for (face = 0u; face < SVGA3D_FACE_MAX; face++) {
                const SVGA3dMaterial *mat = &context->material[face].material;
                if (!context->material[face].valid) {
                    continue;
                }
                y2kbox_diag_log_printf_guaranteed(
                    "VMVGA-D3D9-MATERIAL-STATE seq=%llu cid=%u shid=%u "
                    "valid=%u face=%u d=(%.5g,%.5g,%.5g,%.5g) "
                    "a=(%.5g,%.5g,%.5g,%.5g) s=(%.5g,%.5g,%.5g,%.5g) "
                    "e=(%.5g,%.5g,%.5g,%.5g) p=%.5g\n",
                    (unsigned long long)seq, cid, shader->shid, valid_mats,
                    face, (double)mat->diffuse[0], (double)mat->diffuse[1],
                    (double)mat->diffuse[2], (double)mat->diffuse[3],
                    (double)mat->ambient[0], (double)mat->ambient[1],
                    (double)mat->ambient[2], (double)mat->ambient[3],
                    (double)mat->specular[0], (double)mat->specular[1],
                    (double)mat->specular[2], (double)mat->specular[3],
                    (double)mat->emissive[0], (double)mat->emissive[1],
                    (double)mat->emissive[2], (double)mat->emissive[3],
                    (double)mat->shininess);
            }
        }
        for (light = 0u; light < SVGA3D_NUM_LIGHTS; light++) {
            const VMSVGA3DLightState *ls = &context->light[light];
            if (!ls->enabled_valid || ls->enabled == 0u) {
                continue;
            }
            enabled_lights++;
            if (enabled_lights <= 4u) {
                const SVGA3dLightData *ld = &ls->data;
                y2kbox_diag_log_printf_guaranteed(
                    "VMVGA-D3D9-LIGHT-STATE seq=%llu cid=%u shid=%u idx=%u "
                    "data_valid=%u type=%u dir=(%.5g,%.5g,%.5g) "
                    "d=(%.5g,%.5g,%.5g,%.5g) a=(%.5g,%.5g,%.5g,%.5g) "
                    "s=(%.5g,%.5g,%.5g,%.5g)\n",
                    (unsigned long long)seq, cid, shader->shid, light,
                    ls->data_valid ? 1u : 0u, (unsigned)ld->type,
                    (double)ld->direction[0], (double)ld->direction[1],
                    (double)ld->direction[2], (double)ld->diffuse[0],
                    (double)ld->diffuse[1], (double)ld->diffuse[2],
                    (double)ld->diffuse[3], (double)ld->ambient[0],
                    (double)ld->ambient[1], (double)ld->ambient[2],
                    (double)ld->ambient[3], (double)ld->specular[0],
                    (double)ld->specular[1], (double)ld->specular[2],
                    (double)ld->specular[3]);
            }
        }
        if (enabled_lights == 0u) {
            y2kbox_diag_log_printf_guaranteed(
                "VMVGA-D3D9-LIGHT-STATE seq=%llu cid=%u shid=%u enabled=0\n",
                (unsigned long long)seq, cid, shader->shid);
        }
    }

    if (shader->bytecode != NULL && src_dwords != 0u) {
        char label[32];
        snprintf(label, sizeof(label), "vs%u.raw", shader->shid);
        vmsvga3d_dxvk_trace_shader_bytecode(label, shader->bytecode, src_dwords,
                                            256u);
        if (shader->d3d9_created_normalized && src_dwords >= 2u) {
            uint32_t norm_cap = src_dwords + 128u;
            uint32_t *normalized =
                g_try_malloc((size_t)norm_cap * sizeof(uint32_t));
            uint32_t norm_dwords = 0u;

            if (normalized != NULL &&
                vmsvga3d_d3d9_normalize_legacy_shader_bytecode(
                    VMSVGA3D_D3D9_SHADER_STAGE_VERTEX, shader->bytecode,
                    src_dwords, vertex_decls, vertex_decl_count, normalized,
                    norm_cap, &norm_dwords)) {
                snprintf(label, sizeof(label), "vs%u.norm", shader->shid);
                vmsvga3d_dxvk_trace_shader_bytecode(label, normalized,
                                                    norm_dwords, 256u);
            }
            g_free(normalized);
        }
    }

    for (reg = 0u; reg < SVGA3D_CONSTREG_MAX; reg++) {
        if (!vs_consts[reg].valid) {
            continue;
        }
        valid_consts++;
        if (vs_consts[reg].values[0] != 0u || vs_consts[reg].values[1] != 0u ||
            vs_consts[reg].values[2] != 0u || vs_consts[reg].values[3] != 0u) {
            nonzero_consts++;
        }
    }

    y2kbox_diag_log_printf_guaranteed(
        "VMVGA-D3D9-SHADER-CONSTS seq=%llu cid=%u shid=%u valid=%u nonzero=%u "
        "last_upload=%u+%u\n",
        (unsigned long long)seq, cid, shader->shid, valid_consts,
        nonzero_consts, context->trace_last_vs_const_reg,
        context->trace_last_vs_const_count);

    {
        char cbuf[320];
        Y2KBoxLogBuf lb;
        uint32_t in_line = 0u;

        y2k_lb_init(&lb, cbuf, sizeof(cbuf), true);
        for (reg = 0u; reg < SVGA3D_CONSTREG_MAX && printed < 128u; reg++) {
            bool is_nonzero;
            bool is_key_reg;
            float f[4];

            if (!vs_consts[reg].valid) {
                continue;
            }
            is_nonzero =
                vs_consts[reg].values[0] != 0u ||
                vs_consts[reg].values[1] != 0u ||
                vs_consts[reg].values[2] != 0u ||
                vs_consts[reg].values[3] != 0u;
            is_key_reg = (reg <= 6u) || (reg >= 57u && reg <= 75u) ||
                         (reg >= 81u && reg <= 88u);
            if (!is_nonzero && !is_key_reg) {
                continue;
            }
            memcpy(f, vs_consts[reg].values, sizeof(f));
            if (in_line == 0u) {
                y2k_lb_printf(&lb, "VMVGA-D3D9-SHADER-CONSTS vs=%u ",
                              shader->shid);
            } else {
                y2k_lb_ch(&lb, ' ');
            }
            y2k_lb_printf(&lb, "c%u=(%.5g,%.5g,%.5g,%.5g)", reg, f[0], f[1],
                          f[2], f[3]);
            in_line++;
            printed++;
            if (in_line == 2u) {
                y2k_lb_ch(&lb, '\n');
                y2k_lb_flush(&lb);
                y2k_lb_init(&lb, cbuf, sizeof(cbuf), true);
                in_line = 0u;
            }
        }
        if (in_line != 0u) {
            y2k_lb_ch(&lb, '\n');
            y2k_lb_flush(&lb);
        }
    }

    if (plan != NULL && range != NULL && vertex_decls != NULL &&
        vertex_decl_count != 0u) {
        const uint8_t *sdata[SVGA3D_MAX_VERTEX_ARRAYS] = { NULL };
        size_t ssizes[SVGA3D_MAX_VERTEX_ARRAYS] = { 0 };
        const uint8_t *idata = NULL;
        size_t isize = 0u;
        uint32_t st;
        bool indexed = (plan->action == VMSVGA3D_D3D9_DRAW_ACTION_INDEXED);
        uint32_t icount = indexed
                              ? vmsvga3d_d3d9_primitive_vertex_count(
                                    plan->primitive_type,
                                    plan->primitive_count)
                              : 0u;
        VMSVGA3DD3D9VertexSample sample;

        for (st = 0u; st < stream_count && st < SVGA3D_MAX_VERTEX_ARRAYS;
             st++) {
            if (stream_surfaces[st] != NULL &&
                stream_surfaces[st]->mip_count == 1u &&
                stream_surfaces[st]->mips != NULL) {
                sdata[st] = stream_surfaces[st]->mips[0].data;
                ssizes[st] = stream_surfaces[st]->mips[0].data_size;
            }
        }
        if (indexed && index_surface != NULL &&
            index_surface->mip_count == 1u && index_surface->mips != NULL) {
            idata = index_surface->mips[0].data;
            isize = index_surface->mips[0].data_size;
        }

        if (vmsvga3d_d3d9_sample_draw_vertex(
                elements, vertex_decl_count, streams, stream_count, sdata,
                ssizes, indexed, idata, isize, range->indexWidth,
                plan->indexed.start_index, icount,
                plan->indexed.base_vertex_index, plan->start_vertex, &sample)) {
            char vbuf[512];
            Y2KBoxLogBuf lb;
            uint32_t e;

            y2k_lb_init(&lb, vbuf, sizeof(vbuf), true);
            y2k_lb_printf(
                &lb,
                "VMVGA-D3D9-VERTEX-SAMPLE seq=%llu cid=%u vs=%u rh=%u..%u "
                "bias=%d start_idx=%u idx_range=%u..%u(ok=%u) sample_idx=%u "
                "vidx=%lld elems=",
                (unsigned long long)seq, cid, shader->shid,
                vertex_decls[0].rangeHint.first, vertex_decls[0].rangeHint.last,
                (int)range->indexBias, indexed ? plan->indexed.start_index : 0u,
                sample.scanned_min_idx, sample.scanned_max_idx,
                sample.index_bounds_valid ? 1u : 0u, sample.raw_index,
                (long long)sample.vertex_index);
            for (e = 0u; e < sample.elem_count; e++) {
                if (e != 0u) {
                    y2k_lb_ch(&lb, ' ');
                }
                if (!sample.elem_ok[e]) {
                    y2k_lb_printf(&lb, "u%u.%u:oob",
                                  (uint32_t)sample.elem_usage[e],
                                  (uint32_t)sample.elem_usage_index[e]);
                } else if (sample.elem_type[e] == 0u) {
                    y2k_lb_printf(&lb, "u%u.%u:(%.5g)",
                                  (uint32_t)sample.elem_usage[e],
                                  (uint32_t)sample.elem_usage_index[e],
                                  sample.elem_f[e][0]);
                } else if (sample.elem_type[e] == 1u) {
                    y2k_lb_printf(&lb, "u%u.%u:(%.5g,%.5g)",
                                  (uint32_t)sample.elem_usage[e],
                                  (uint32_t)sample.elem_usage_index[e],
                                  sample.elem_f[e][0], sample.elem_f[e][1]);
                } else if (sample.elem_type[e] == 2u) {
                    y2k_lb_printf(&lb, "u%u.%u:(%.5g,%.5g,%.5g)",
                                  (uint32_t)sample.elem_usage[e],
                                  (uint32_t)sample.elem_usage_index[e],
                                  sample.elem_f[e][0], sample.elem_f[e][1],
                                  sample.elem_f[e][2]);
                } else if (sample.elem_type[e] == 3u) {
                    y2k_lb_printf(&lb, "u%u.%u:(%.5g,%.5g,%.5g,%.5g)",
                                  (uint32_t)sample.elem_usage[e],
                                  (uint32_t)sample.elem_usage_index[e],
                                  sample.elem_f[e][0], sample.elem_f[e][1],
                                  sample.elem_f[e][2], sample.elem_f[e][3]);
                } else if (sample.elem_type[e] == 5u) {
                    y2k_lb_printf(&lb, "u%u.%u:ub4[%u,%u,%u,%u]",
                                  (uint32_t)sample.elem_usage[e],
                                  (uint32_t)sample.elem_usage_index[e],
                                  (uint32_t)(sample.elem_u32[e] & 0xFFu),
                                  (uint32_t)((sample.elem_u32[e] >> 8) & 0xFFu),
                                  (uint32_t)((sample.elem_u32[e] >> 16) & 0xFFu),
                                  (uint32_t)((sample.elem_u32[e] >> 24) & 0xFFu));
                } else {
                    y2k_lb_printf(&lb, "u%u.%u:0x%08x",
                                  (uint32_t)sample.elem_usage[e],
                                  (uint32_t)sample.elem_usage_index[e],
                                  sample.elem_u32[e]);
                }
            }
            y2k_lb_ch(&lb, '\n');
            y2k_lb_flush(&lb);
        }
    }
}

VMSVGA3DD3D9AccelResult vmsvga3d_d3d9_runtime_draw_primitives(
    struct vmsvga_state_s *s, uint32_t cid, uint32_t vertex_decl_count,
    const SVGA3dVertexDecl *vertex_decls, uint32_t range_count,
    const SVGA3dPrimitiveRange *ranges, uint32_t divisor_count,
    const SVGA3dVertexDivisor *divisors)
{
    VMSVGA3DContext *context;
    VMSVGA3DD3D9VertexElement elements[SVGA3D_MAX_VERTEX_ARRAYS + 1];
    VMSVGA3DD3D9VertexStream streams[SVGA3D_MAX_VERTEX_ARRAYS];
    VMSVGA3DSurface *stream_surfaces[SVGA3D_MAX_VERTEX_ARRAYS];
    uint32_t stream_elem_end[SVGA3D_MAX_VERTEX_ARRAYS];
    bool stream_exact[SVGA3D_MAX_VERTEX_ARRAYS];
    VMSVGA3DD3D9DrawBatchPlan batch;
    VMSVGA3DD3D9DrawRangePlan range_plans[SVGA3D_MAX_DRAW_PRIMITIVE_RANGES];
    VMSVGA3DD3D9RangeIdxBounds range_idx_bounds[SVGA3D_MAX_DRAW_PRIMITIVE_RANGES];
    bool range_plans_cached = false;
    bool range_plans_valid = false;
    uint32_t cached_vb0_bytes = 0;
    void *declaration = NULL;
    uint32_t stream_count = 0;
    uint32_t vertex_buffer_bytes;
    uint32_t i;
    bool scene_started = false;
    bool success = false;
    bool reset_state = false;
    bool full_replay = false;
    bool trace = VMVGA_TRACE_LOCAL_ENABLED(VMVGA_TRACE_3D);
    bool deep_draw = trace &&
                      (VMVGA_TRACE_DEEP_D3D9_DRAW ||
                       vmsvga_trace_detail_enabled(s));
    const char *failure_stage = NULL;
    uint32_t failure_range = UINT32_MAX;
    uint64_t perf_total_start = 0;
    uint64_t perf_layout_start = 0;
    uint64_t perf_state_start = 0;
    uint64_t perf_submit_start = 0;
    uint64_t perf_tail_start = 0;
    uint64_t perf_tail_phase_start = 0;
    uint64_t perf_tail_state_start = 0;

    if (s == NULL || !vmsvga3d_dxvk_ready(s->dxvk) || s->svga3d == NULL ||
        vertex_decls == NULL || ranges == NULL || vertex_decl_count == 0 ||
        range_count == 0 ||
        (divisor_count != 0 && divisors == NULL) ||
        (context = vmsvga3d_context(s, cid)) == NULL) {
        if (trace) {
            y2kbox_diag_log_printf_guaranteed(
                    "VMVGA-D3D9-DRAW unavailable cid=%u decls=%u ranges=%u "
                    "divisors=%u state=%u dxvk=%u vertex=%u range=%u "
                    "divisor_ptr=%u context=%u\n",
                    cid, vertex_decl_count, range_count, divisor_count,
                    s != NULL && s->svga3d != NULL,
                    s != NULL && vmsvga3d_dxvk_ready(s->dxvk),
                    vertex_decls != NULL, ranges != NULL,
                    divisor_count == 0 || divisors != NULL,
                    s != NULL && s->svga3d != NULL &&
                        vmsvga3d_context(s, cid) != NULL);
        }
        return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
    }

    perf_total_start = qemu_perf_stats_begin(
        QEMU_PERF_VMVGA_D3D9_DRAW_TOTAL);



    perf_layout_start = qemu_perf_stats_begin(
        QEMU_PERF_VMVGA_D3D9_DRAW_LAYOUT);
    if (!vmsvga3d_d3d9_vertex_layout(
            vertex_decls, vertex_decl_count, divisors, divisor_count, elements,
            G_N_ELEMENTS(elements), streams, G_N_ELEMENTS(streams),
            &stream_count)) {
        failure_stage = "vertex-layout";
        goto out;
    }



    if (!vmsvga3d_d3d9_draw_batch_plan(stream_count, vertex_decl_count,
                                        divisor_count, &batch)) {
        failure_stage = "batch-plan";
        goto out;
    }

    qemu_perf_stats_end(QEMU_PERF_VMVGA_D3D9_DRAW_LAYOUT,
                        perf_layout_start);
    perf_layout_start = 0;

    /* A new context still needs a pristine native D3D9 state and a complete
     * replay.  Shader bindings and constants are independent D3D9 state, so a
     * shader switch only needs the dirty shader stage rather than replaying
     * render targets, fixed-function state, and all texture stages. */
    perf_state_start = qemu_perf_stats_begin(
        QEMU_PERF_VMVGA_D3D9_DRAW_STATE);
    reset_state = context->legacy_full_replay ||
                  s->svga3d->active_legacy_context_id != cid;
    full_replay = reset_state;
    if (reset_state && !vmsvga3d_dxvk_reset_state(s->dxvk)) {
        failure_stage = "reset-state-before";
        goto out;
    }
    if ((full_replay ||
         (context->legacy_pipeline_dirty &
          VMSVGA3D_LEGACY_PIPELINE_DIRTY_TARGETS) != 0) &&
        !vmsvga3d_dxvk_apply_context_targets(s, context, full_replay)) {
        failure_stage = "apply-targets";
        goto out;
    }
    if ((full_replay ||
         (context->legacy_pipeline_dirty &
          VMSVGA3D_LEGACY_PIPELINE_DIRTY_FIXED) != 0) &&
        !vmsvga3d_dxvk_apply_context_fixed_state(s, context, full_replay)) {
        failure_stage = "apply-fixed-state";
        goto out;
    }
    if ((full_replay ||
         (context->legacy_pipeline_dirty &
          VMSVGA3D_LEGACY_PIPELINE_DIRTY_TEXTURES) != 0) &&
        !vmsvga3d_dxvk_apply_context_textures(s, context, trace,
                                               full_replay)) {
        failure_stage = "apply-textures";
        goto out;
    }
    if ((full_replay ||
         (context->legacy_pipeline_dirty &
          VMSVGA3D_LEGACY_PIPELINE_DIRTY_SHADERS) != 0) &&
        !vmsvga3d_dxvk_apply_context_shaders(s, context, cid, vertex_decls,
                                             vertex_decl_count, trace,
                                             full_replay)) {
        failure_stage = "apply-shaders";
        goto out;
    }

    {
        static uint32_t vdecl_fail_trace_count;
        int32_t vdecl_hr = 0;

        if (!trace) {
            vdecl_fail_trace_count = 0;
        }
        declaration = vmsvga3d_dxvk_vertex_declaration_get_cached_with_hr(
            s->dxvk, elements, &vdecl_hr);
        if (declaration == NULL) {
            if (trace && vdecl_fail_trace_count < 16u) {
                char el_buf[1024];
                Y2KBoxLogBuf lb;

                vdecl_fail_trace_count++;
                y2k_lb_init(&lb, el_buf, sizeof(el_buf), true);
                y2k_lb_printf(&lb,
                              "VMVGA-D3D9-VDECL create-fail cid=%u hr=0x%08x "
                              "decls=%u el=",
                              cid, (uint32_t)vdecl_hr, vertex_decl_count);
                for (i = 0; i < vertex_decl_count; i++) {
                    if (i != 0u) {
                        y2k_lb_ch(&lb, ' ');
                    }
                    y2k_lb_printf(&lb, "[%u:s=%u off=%u t=%u m=%u u=%u.%u]",
                                  i, (uint32_t)elements[i].stream,
                                  (uint32_t)elements[i].offset,
                                  (uint32_t)elements[i].type,
                                  (uint32_t)elements[i].method,
                                  (uint32_t)elements[i].usage,
                                  (uint32_t)elements[i].usage_index);
                }
                y2k_lb_ch(&lb, '\n');
                y2k_lb_flush(&lb);
            }
            failure_stage = "get-vertex-declaration";
            goto out;
        }
    }
    if (!vmsvga3d_dxvk_vertex_declaration_bind(s->dxvk, declaration)) {
        failure_stage = "bind-vertex-declaration";
        goto out;
    }
    qemu_perf_stats_end(QEMU_PERF_VMVGA_D3D9_DRAW_STATE,
                        perf_state_start);
    perf_state_start = 0;

    if (range_count <= SVGA3D_MAX_DRAW_PRIMITIVE_RANGES &&
        vertex_decls[0].array.surfaceId < SVGA3D_MAX_SURFACE_IDS &&
        s->svga3d->surfaces[vertex_decls[0].array.surfaceId] != NULL &&
        s->svga3d->surfaces[vertex_decls[0].array.surfaceId]->storage_bytes <=
            UINT32_MAX) {
        uint32_t r;

        cached_vb0_bytes =
            (uint32_t)s->svga3d->surfaces[vertex_decls[0].array.surfaceId]
                ->storage_bytes;
        range_plans_cached = true;
        range_plans_valid = true;
        for (r = 0; r < range_count; r++) {
            range_idx_bounds[r].scanned = false;
            range_idx_bounds[r].ok = false;
            range_idx_bounds[r].min_idx = 0;
            range_idx_bounds[r].max_idx = 0;
            if (range_plans_valid &&
                !vmsvga3d_d3d9_draw_range_plan(&vertex_decls[0], &ranges[r],
                                               cached_vb0_bytes,
                                               &range_plans[r])) {
                range_plans_valid = false;
            }
        }
    }

    for (i = 0; i < stream_count; i++) {
        VMSVGA3DSurface *surface;
        uint32_t needed_end = UINT32_MAX;

        if (streams[i].surface_id >= SVGA3D_MAX_SURFACE_IDS) {
            failure_stage = "stream-sid-range";
            goto out;
        }
        surface = s->svga3d->surfaces[streams[i].surface_id];
        if (surface == NULL) {
            failure_stage = "stream-surface-missing";
            goto out;
        }
        stream_surfaces[i] = surface;
        stream_elem_end[i] = streams[i].stride;
        stream_exact[i] = streams[i].frequency == 1u && streams[i].stride != 0;
        if (stream_exact[i]) {
            uint32_t j;
            uint32_t decl_end = streams[i].first_decl + streams[i].decl_count;
            for (j = streams[i].first_decl; j < decl_end; j++) {
                uint32_t elem_size =
                    vmsvga3d_d3d9_decl_type_size(elements[j].type);
                uint32_t elem_end;
                if (elem_size == 0) {
                    stream_exact[i] = false;
                    break;
                }
                elem_end = (uint32_t)elements[j].offset + elem_size;
                if (elem_end > stream_elem_end[i]) {
                    stream_elem_end[i] = elem_end;
                }
            }
        }
        {
            bool bounds_computed = false;
            bool bounds_ok = false;
            uint32_t min_needed = 0;
            uint32_t max_needed = 0;

            if (stream_exact[i] &&
                vmsvga3d_dxvk_surface_wants_bounded_draw_flush(
                    surface->dxvk_surface)) {
                bounds_computed = true;
                bounds_ok = vmsvga3d_d3d9_compute_stream_byte_bounds(
                    s, &vertex_decls[0], surface, &streams[i],
                    stream_elem_end[i], range_count, ranges,
                    range_plans_cached, range_plans_valid, range_plans,
                    range_idx_bounds, &min_needed, &max_needed);
                if (bounds_ok && max_needed > 0 &&
                    max_needed < surface->storage_bytes) {
                    needed_end = max_needed;
                }
            }
            {
                uint64_t resource_start = qemu_perf_stats_begin(
                    QEMU_PERF_VMVGA_D3D9_DRAW_RESOURCE);
                bool materialized = vmsvga3d_dxvk_materialize_buffer_bounded(
                    s, surface, VMSVGA3D_D3D9_RESOURCE_USE_VERTEX_BUFFER, 0,
                    needed_end);

                if (materialized &&
                    vmsvga3d_dxvk_surface_is_sparse_buffer(
                        surface->dxvk_surface)) {
                    uint32_t ensure_off = 0;
                    uint32_t ensure_size =
                        surface->storage_bytes <= UINT32_MAX
                            ? (uint32_t)surface->storage_bytes
                            : 0;
                    if (!bounds_computed && stream_exact[i]) {
                        bounds_computed = true;
                        bounds_ok = vmsvga3d_d3d9_compute_stream_byte_bounds(
                            s, &vertex_decls[0], surface, &streams[i],
                            stream_elem_end[i], range_count, ranges,
                            range_plans_cached, range_plans_valid, range_plans,
                            range_idx_bounds, &min_needed, &max_needed);
                    }
                    if (bounds_ok && max_needed > min_needed) {
                        ensure_off = min_needed;
                        ensure_size = max_needed - min_needed;
                    }
                    materialized =
                        vmsvga3d_dxvk_surface_ensure_buffer_populated(
                            s->dxvk, surface->dxvk_surface,
                            surface->mip_count == 1 && surface->mips != NULL
                                ? surface->mips[0].data
                                : NULL,
                            surface->mip_count == 1 && surface->mips != NULL
                                ? surface->mips[0].data_size
                                : 0,
                            ensure_off, ensure_size);
                }

                qemu_perf_stats_end(QEMU_PERF_VMVGA_D3D9_DRAW_RESOURCE,
                                    resource_start);
                if (!materialized) {
                    failure_stage = "materialize-vertex-buffer";
                    goto out;
                }
            }
        }
    }

    for (i = 0; i < stream_count; i++) {
        if (!vmsvga3d_dxvk_set_stream_source(
                s->dxvk, i, stream_surfaces[i]->dxvk_surface,
                streams[i].source_offset, streams[i].stride)) {
            failure_stage = "set-stream-source";
            goto out;
        }
        if (!vmsvga3d_dxvk_set_stream_frequency(
                s->dxvk, i, streams[i].frequency)) {
            failure_stage = "set-stream-frequency";
            goto out;
        }
    }

    if (vertex_decls[0].array.surfaceId >= SVGA3D_MAX_SURFACE_IDS) {
        failure_stage = "vertex-buffer-sid-range";
        goto out;
    }
    if (s->svga3d->surfaces[vertex_decls[0].array.surfaceId] == NULL) {
        failure_stage = "vertex-buffer-missing";
        goto out;
    }
    if (s->svga3d->surfaces[vertex_decls[0].array.surfaceId]->storage_bytes >
        UINT32_MAX) {
        failure_stage = "vertex-buffer-too-large";
        goto out;
    }

    vertex_buffer_bytes = (uint32_t)s->svga3d
                              ->surfaces[vertex_decls[0].array.surfaceId]
                              ->storage_bytes;

    if (batch.begin_scene && !vmsvga3d_dxvk_begin_scene(s->dxvk)) {
        failure_stage = "begin-scene";
        goto out;
    }
    scene_started = batch.begin_scene;

    for (i = 0; i < range_count; i++) {
        VMSVGA3DD3D9DrawRangePlan plan;

        if (range_plans_cached && range_plans_valid &&
            cached_vb0_bytes == vertex_buffer_bytes) {
            plan = range_plans[i];
        } else if (!vmsvga3d_d3d9_draw_range_plan(&vertex_decls[0], &ranges[i],
                                                  vertex_buffer_bytes, &plan)) {
            failure_range = i;
            failure_stage = "range-plan";
            goto out;
        }

        if (vmsvga_trace_detail_enabled(s)) {
            uint64_t geom_t0 = y2kbox_diag_log_timer_begin();
            VMSVGA3DD3D9VertexBounds position_bounds = { 0 };
            VMSVGA3DD3D9VertexBounds uv_bounds = { 0 };
            VMSVGA3DSurface *geometry_index_surface = NULL;
            const char *bounds_reason;
            bool bounds_ok;
            char geom_line[512];
            Y2KBoxLogBuf lb;

            if (plan.action == VMSVGA3D_D3D9_DRAW_ACTION_INDEXED &&
                plan.index_surface_id < SVGA3D_MAX_SURFACE_IDS) {
                geometry_index_surface =
                    s->svga3d->surfaces[plan.index_surface_id];
            }
            bounds_ok = vmsvga3d_d3d9_decode_geometry_bounds(
                stream_surfaces, streams, elements, vertex_decls,
                vertex_decl_count, &plan, &ranges[i],
                geometry_index_surface, stream_count, &position_bounds,
                &uv_bounds, &bounds_reason);

            y2k_lb_init(&lb, geom_line, sizeof(geom_line), false);
            y2k_lb_lit(&lb, "VMVGA-D3D9-GEOMETRY seq=");
            y2k_lb_u64(&lb, vmsvga_trace_event_sequence(s));
            y2k_lb_lit(&lb, " cid=");
            y2k_lb_u32(&lb, cid);
            y2k_lb_lit(&lb, " range=");
            y2k_lb_u32(&lb, i);
            y2k_lb_lit(&lb, " target=");
            y2k_lb_u32(&lb, context->render_targets[SVGA3D_RT_COLOR0].sid);
            y2k_lb_ch(&lb, ':');
            y2k_lb_u32(&lb, context->render_targets[SVGA3D_RT_COLOR0].face);
            y2k_lb_ch(&lb, ':');
            y2k_lb_u32(&lb, context->render_targets[SVGA3D_RT_COLOR0].mipmap);
            y2k_lb_lit(&lb, " viewport=");
            y2k_lb_u32(&lb, context->viewport.x);
            y2k_lb_ch(&lb, ',');
            y2k_lb_u32(&lb, context->viewport.y);
            y2k_lb_ch(&lb, '/');
            y2k_lb_u32(&lb, context->viewport.w);
            y2k_lb_ch(&lb, 'x');
            y2k_lb_u32(&lb, context->viewport.h);
            y2k_lb_lit(&lb, " prim=");
            y2k_lb_u32(&lb, plan.primitive_type);
            y2k_lb_lit(&lb, " count=");
            y2k_lb_u32(&lb, plan.primitive_count);
            y2k_lb_lit(&lb, " indexed=");
            y2k_lb_u32(&lb, plan.action == VMSVGA3D_D3D9_DRAW_ACTION_INDEXED);
            y2k_lb_lit(&lb, " start_vertex=");
            y2k_lb_u32(&lb, plan.start_vertex);
            y2k_lb_lit(&lb, " min_vertex=");
            y2k_lb_u32(&lb, plan.indexed.min_vertex_index);
            y2k_lb_lit(&lb, " vertex_count=");
            y2k_lb_u32(&lb, plan.indexed.num_vertices);
            y2k_lb_lit(&lb, " index_sid=");
            y2k_lb_u32(&lb, plan.index_surface_id);
            y2k_lb_lit(&lb, " index_offset=");
            y2k_lb_u32(&lb, ranges[i].indexArray.offset);
            y2k_lb_lit(&lb, " index_width=");
            y2k_lb_u32(&lb, ranges[i].indexWidth);
            y2k_lb_lit(&lb, " streams=");
            y2k_lb_u32(&lb, stream_count);
            y2k_lb_lit(&lb, " position_bounds=");
            if (position_bounds.valid) {
                y2k_lb_printf(&lb, "x=%.6g..%.6g,y=%.6g..%.6g",
                              position_bounds.min[0], position_bounds.max[0],
                              position_bounds.min[1], position_bounds.max[1]);
                if (position_bounds.components >= 3) {
                    y2k_lb_printf(&lb, ",z=%.6g..%.6g",
                                  position_bounds.min[2],
                                  position_bounds.max[2]);
                }
            } else {
                y2k_lb_lit(&lb, "unavailable");
            }
            y2k_lb_lit(&lb, " uv_bounds=");
            if (uv_bounds.valid) {
                y2k_lb_printf(&lb, "u=%.6g..%.6g,v=%.6g..%.6g",
                              uv_bounds.min[0], uv_bounds.max[0],
                              uv_bounds.min[1], uv_bounds.max[1]);
            } else {
                y2k_lb_lit(&lb, "unavailable");
            }
            y2k_lb_lit(&lb, " position_refs=");
            y2k_lb_u32(&lb, position_bounds.samples);
            y2k_lb_lit(&lb, " uv_refs=");
            y2k_lb_u32(&lb, uv_bounds.samples);
            y2k_lb_lit(&lb, " bounds_ok=");
            y2k_lb_u32(&lb, bounds_ok ? 1u : 0u);
            y2k_lb_lit(&lb, " bounds_reason=");
            y2k_lb_str(&lb, bounds_reason);
            y2k_lb_ch(&lb, '\n');
            y2k_lb_flush(&lb);
            if (i == 0u) {
                uint32_t vs_shid = context->bound_shader[0];
                if (context->trace_diag_capture_gen != s->trace_capture_gen) {
                    context->trace_diag_capture_gen = s->trace_capture_gen;
                    context->trace_diag_shader_budget = 24u;
                    context->trace_diag_texture_budget = 64u;
                }
                if (vs_shid < SVGA3D_MAX_SHADERIDS &&
                    context->shader[0][vs_shid] != NULL &&
                    context->shader[0][vs_shid]->trace_diag_capture_gen !=
                        s->trace_capture_gen &&
                    context->trace_diag_shader_budget > 0u) {
                    VMSVGA3DShader *vs_shader = context->shader[0][vs_shid];
                    vs_shader->trace_diag_capture_gen = s->trace_capture_gen;
                    context->trace_diag_shader_budget--;
                    vmsvga3d_dxvk_trace_vs_draw_diag(
                        s, context, cid, vs_shader, vertex_decls,
                        vertex_decl_count, elements, streams, stream_surfaces,
                        stream_count, &plan, &ranges[i],
                        geometry_index_surface);
                }
            }
            y2kbox_diag_log_timer_end(Y2KBOX_LOG_SEC_GEOMETRY, geom_t0);
        }



        if (plan.action == VMSVGA3D_D3D9_DRAW_ACTION_NONINDEXED) {
            if (plan.unbind_indices &&
                !vmsvga3d_dxvk_set_indices(s->dxvk, NULL)) {
                failure_range = i;
                failure_stage = "unbind-indices";
                goto out;
            }
            {
                uint32_t vertex_count = vmsvga3d_d3d9_primitive_vertex_count(
                    plan.primitive_type, plan.primitive_count);
                bool range_exact =
                    vertex_count != 0 &&
                    plan.start_vertex <= UINT32_MAX - (vertex_count - 1u);
                vmsvga3d_d3d9_mark_streams_inflight(
                    stream_surfaces, streams, stream_elem_end, stream_exact,
                    stream_count, range_exact, plan.start_vertex,
                    range_exact ? plan.start_vertex + vertex_count - 1u : 0u);
            }
            perf_submit_start = qemu_perf_stats_begin(
                QEMU_PERF_VMVGA_D3D9_DRAW_SUBMIT);
            if (!vmsvga3d_dxvk_draw_primitive(
                    s->dxvk, plan.primitive_type, plan.start_vertex,
                    plan.primitive_count)) {
                qemu_perf_stats_end(QEMU_PERF_VMVGA_D3D9_DRAW_SUBMIT,
                                    perf_submit_start);
                perf_submit_start = 0;
                failure_range = i;
                failure_stage = "draw-primitive";
                goto out;
            }
            qemu_perf_stats_end(QEMU_PERF_VMVGA_D3D9_DRAW_SUBMIT,
                                perf_submit_start);
            perf_submit_start = 0;
            qemu_perf_stats_add_work(QEMU_PERF_VMVGA_D3D9_DRAW_SUBMIT,
                                     plan.primitive_count);

        } else {
            VMSVGA3DSurface *index_surface;

            if (plan.index_surface_id >= SVGA3D_MAX_SURFACE_IDS) {
                failure_range = i;
                failure_stage = "index-sid-range";
                goto out;
            }
            index_surface = s->svga3d->surfaces[plan.index_surface_id];
            if (index_surface == NULL) {
                failure_range = i;
                failure_stage = "index-surface-missing";
                goto out;
            }
            {
                uint64_t resource_start = qemu_perf_stats_begin(
                    QEMU_PERF_VMVGA_D3D9_DRAW_RESOURCE);
                bool materialized = vmsvga3d_dxvk_materialize_buffer(
                    s, index_surface,
                    VMSVGA3D_D3D9_RESOURCE_USE_INDEX_BUFFER,
                    ranges[i].indexWidth);

                if (materialized &&
                    vmsvga3d_dxvk_surface_is_sparse_buffer(
                        index_surface->dxvk_surface)) {
                    uint32_t idx_count = vmsvga3d_d3d9_primitive_vertex_count(
                        plan.primitive_type, plan.indexed.primitive_count);
                    uint32_t ensure_off = 0;
                    uint32_t ensure_size =
                        index_surface->storage_bytes <= UINT32_MAX
                            ? (uint32_t)index_surface->storage_bytes
                            : 0;
                    if (idx_count != 0) {
                        uint64_t idx_start =
                            (uint64_t)plan.indexed.start_index *
                            ranges[i].indexWidth;
                        uint64_t idx_bytes =
                            (uint64_t)idx_count * ranges[i].indexWidth;
                        if (idx_start <= UINT32_MAX &&
                            idx_bytes <= UINT32_MAX) {
                            ensure_off = (uint32_t)idx_start;
                            ensure_size = (uint32_t)idx_bytes;
                        }
                    }
                    materialized =
                        vmsvga3d_dxvk_surface_ensure_buffer_populated(
                            s->dxvk, index_surface->dxvk_surface,
                            index_surface->mip_count == 1 &&
                                    index_surface->mips != NULL
                                ? index_surface->mips[0].data
                                : NULL,
                            index_surface->mip_count == 1 &&
                                    index_surface->mips != NULL
                                ? index_surface->mips[0].data_size
                                : 0,
                            ensure_off, ensure_size);
                }

                qemu_perf_stats_end(QEMU_PERF_VMVGA_D3D9_DRAW_RESOURCE,
                                    resource_start);
                if (!materialized) {
                    failure_range = i;
                    failure_stage = "materialize-index-buffer";
                    goto out;
                }
            }

            if (!vmsvga3d_dxvk_set_indices(s->dxvk,
                                           index_surface->dxvk_surface)) {
                failure_range = i;
                failure_stage = "set-indices";
                goto out;
            }
            {
                uint32_t index_count = vmsvga3d_d3d9_primitive_vertex_count(
                    plan.primitive_type, plan.indexed.primitive_count);
                bool any_vb_needs_exact = false;
                uint32_t k;

                if (index_count != 0) {
                    uint64_t idx_start =
                        (uint64_t)plan.indexed.start_index *
                        ranges[i].indexWidth;
                    uint64_t idx_bytes =
                        (uint64_t)index_count * ranges[i].indexWidth;
                    if (idx_start <= UINT32_MAX && idx_bytes <= UINT32_MAX) {
                        vmsvga3d_dxvk_surface_mark_buffer_drawn_range(
                            index_surface->dxvk_surface, (uint32_t)idx_start,
                            (uint32_t)idx_bytes);
                    } else {
                        vmsvga3d_dxvk_surface_mark_buffer_drawn_all(
                            index_surface->dxvk_surface);
                    }
                } else {
                    vmsvga3d_dxvk_surface_mark_buffer_drawn_all(
                        index_surface->dxvk_surface);
                }

                for (k = 0; k < stream_count; k++) {
                    if (!vmsvga3d_dxvk_surface_buffer_fully_inflight(
                            stream_surfaces[k]->dxvk_surface)) {
                        any_vb_needs_exact = true;
                        break;
                    }
                }

                if (any_vb_needs_exact) {
                    uint32_t min_idx = 0;
                    uint32_t max_idx = 0;
                    bool scan_ok;

                    if (range_plans_cached && range_plans_valid &&
                        cached_vb0_bytes == vertex_buffer_bytes &&
                        range_idx_bounds[i].scanned) {
                        scan_ok = range_idx_bounds[i].ok;
                        min_idx = range_idx_bounds[i].min_idx;
                        max_idx = range_idx_bounds[i].max_idx;
                    } else {
                        scan_ok =
                            index_surface->mip_count == 1 &&
                            index_surface->mips != NULL &&
                            vmsvga3d_d3d9_scan_index_bounds(
                                index_surface->mips[0].data,
                                index_surface->mips[0].data_size,
                                ranges[i].indexWidth, plan.indexed.start_index,
                                index_count, &min_idx, &max_idx);
                    }
                    bool range_exact = false;
                    uint32_t min_v = 0;
                    uint32_t max_v = 0;

                    if (scan_ok && vmsvga3d_dxvk_d3d9_software_vp(s->dxvk)) {
                        if (plan.indexed.num_vertices == 0 ||
                            plan.indexed.min_vertex_index >
                                UINT32_MAX - (plan.indexed.num_vertices - 1u)) {
                            scan_ok = false;
                        } else {
                            uint32_t sw_min = plan.indexed.min_vertex_index;
                            uint32_t sw_max = sw_min +
                                              plan.indexed.num_vertices - 1u;
                            if (sw_min < min_idx) {
                                min_idx = sw_min;
                            }
                            if (sw_max > max_idx) {
                                max_idx = sw_max;
                            }
                        }
                    }

                    if (scan_ok) {
                        int64_t signed_min =
                            (int64_t)plan.indexed.base_vertex_index +
                            (int64_t)min_idx;
                        int64_t signed_max =
                            (int64_t)plan.indexed.base_vertex_index +
                            (int64_t)max_idx;
                        if (signed_min >= 0 && signed_max >= signed_min &&
                            signed_max <= UINT32_MAX) {
                            range_exact = true;
                            min_v = (uint32_t)signed_min;
                            max_v = (uint32_t)signed_max;
                        }
                    }

                    vmsvga3d_d3d9_mark_streams_inflight(
                        stream_surfaces, streams, stream_elem_end, stream_exact,
                        stream_count, range_exact, min_v, max_v);
                }
            }
            perf_submit_start = qemu_perf_stats_begin(
                QEMU_PERF_VMVGA_D3D9_DRAW_SUBMIT);
            if (!vmsvga3d_dxvk_draw_indexed_primitive(
                    s->dxvk, plan.primitive_type,
                    plan.indexed.base_vertex_index,
                    plan.indexed.min_vertex_index, plan.indexed.num_vertices,
                    plan.indexed.start_index,
                    plan.indexed.primitive_count)) {
                qemu_perf_stats_end(QEMU_PERF_VMVGA_D3D9_DRAW_SUBMIT,
                                    perf_submit_start);
                perf_submit_start = 0;
                failure_range = i;
                failure_stage = "draw-indexed-primitive";
                goto out;
            }
            qemu_perf_stats_end(QEMU_PERF_VMVGA_D3D9_DRAW_SUBMIT,
                                perf_submit_start);
            perf_submit_start = 0;
            qemu_perf_stats_add_work(QEMU_PERF_VMVGA_D3D9_DRAW_SUBMIT,
                                     plan.indexed.primitive_count);

        }
    }

    if (batch.end_scene) {
        if (!vmsvga3d_dxvk_end_scene(s->dxvk)) {
            scene_started = false;
            failure_stage = "end-scene";
            goto out;
        }
        scene_started = false;
    }

    success = true;

out:
    perf_tail_start = qemu_perf_stats_begin(
        QEMU_PERF_VMVGA_D3D9_DRAW_TAIL_TOTAL);
    qemu_perf_stats_end(QEMU_PERF_VMVGA_D3D9_DRAW_TOTAL,
                        perf_total_start);
    qemu_perf_stats_end(QEMU_PERF_VMVGA_D3D9_DRAW_LAYOUT,
                        perf_layout_start);
    qemu_perf_stats_end(QEMU_PERF_VMVGA_D3D9_DRAW_STATE,
                        perf_state_start);
    qemu_perf_stats_end(QEMU_PERF_VMVGA_D3D9_DRAW_SUBMIT,
                        perf_submit_start);
    if (trace && !success) {
        perf_tail_phase_start = qemu_perf_stats_begin(
            QEMU_PERF_VMVGA_D3D9_DRAW_TAIL_TRACE);
        if (failure_range == UINT32_MAX) {
            y2kbox_diag_log_printf_guaranteed(
                    "VMVGA-D3D9-DRAW fail cid=%u stage=%s\n",
                    cid, failure_stage != NULL ? failure_stage : "unknown");
        } else {
            y2kbox_diag_log_printf_guaranteed(
                    "VMVGA-D3D9-DRAW fail cid=%u range=%u stage=%s\n",
                    cid, failure_range,
                    failure_stage != NULL ? failure_stage : "unknown");
        }
        qemu_perf_stats_end(QEMU_PERF_VMVGA_D3D9_DRAW_TAIL_TRACE,
                            perf_tail_phase_start);
    }

    if (scene_started) {
        if (trace) {
            perf_tail_phase_start = qemu_perf_stats_begin(
                QEMU_PERF_VMVGA_D3D9_DRAW_TAIL_TRACE);
            y2kbox_diag_log_printf_guaranteed(
                    "VMVGA-D3D9-DRAW cleanup cid=%u forced-end-scene\n",
                    cid);
            qemu_perf_stats_end(QEMU_PERF_VMVGA_D3D9_DRAW_TAIL_TRACE,
                                perf_tail_phase_start);
        }
        perf_tail_phase_start = qemu_perf_stats_begin(
            QEMU_PERF_VMVGA_D3D9_DRAW_TAIL_END_SCENE);
        (void)vmsvga3d_dxvk_end_scene(s->dxvk);
        qemu_perf_stats_end(QEMU_PERF_VMVGA_D3D9_DRAW_TAIL_END_SCENE,
                            perf_tail_phase_start);
    }

    perf_tail_state_start = qemu_perf_stats_begin(
        QEMU_PERF_VMVGA_D3D9_DRAW_TAIL_STATE);
    if (success) {
        context->legacy_full_replay = false;
        s->svga3d->active_legacy_context_id = cid;
    } else {
        context->legacy_full_replay = true;
        s->svga3d->active_legacy_context_id = SVGA3D_INVALID_ID;
        perf_tail_phase_start = qemu_perf_stats_begin(
            QEMU_PERF_VMVGA_D3D9_DRAW_TAIL_RESET_STATE);
        {
            bool reset_ok = vmsvga3d_dxvk_reset_state(s->dxvk);

            qemu_perf_stats_end(QEMU_PERF_VMVGA_D3D9_DRAW_TAIL_RESET_STATE,
                                perf_tail_phase_start);
            if (!reset_ok && trace) {
                perf_tail_phase_start = qemu_perf_stats_begin(
                    QEMU_PERF_VMVGA_D3D9_DRAW_TAIL_TRACE);
                y2kbox_diag_log_printf_guaranteed(
                        "VMVGA-D3D9-DRAW fail cid=%u stage=reset-state-after\n",
                        cid);
                qemu_perf_stats_end(QEMU_PERF_VMVGA_D3D9_DRAW_TAIL_TRACE,
                                    perf_tail_phase_start);
            }
        }
    }
    qemu_perf_stats_end(QEMU_PERF_VMVGA_D3D9_DRAW_TAIL_STATE,
                        perf_tail_state_start);

    if (deep_draw && success) {
        uint64_t draw_log_t0 = y2kbox_diag_log_timer_begin();
        char draw_line[1024];
        Y2KBoxLogBuf lb;

        perf_tail_phase_start = qemu_perf_stats_begin(
            QEMU_PERF_VMVGA_D3D9_DRAW_TAIL_TRACE);
        y2k_lb_init(&lb, draw_line, sizeof(draw_line), false);
        y2k_lb_lit(&lb, "VMVGA-D3D9-DRAW result=OK seq=");
        y2k_lb_u64(&lb, vmsvga_trace_event_sequence(s));
        y2k_lb_lit(&lb, " cid=");
        y2k_lb_u32(&lb, cid);
        y2k_lb_lit(&lb, " decls=");
        y2k_lb_u32(&lb, vertex_decl_count);
        y2k_lb_lit(&lb, " ranges=");
        y2k_lb_u32(&lb, range_count);
        y2k_lb_lit(&lb, " streams=");
        y2k_lb_u32(&lb, stream_count);
        y2k_lb_lit(&lb, " rt0=");
        y2k_lb_u32(&lb, context->render_targets[SVGA3D_RT_COLOR0].sid);
        y2k_lb_ch(&lb, ':');
        y2k_lb_u32(&lb, context->render_targets[SVGA3D_RT_COLOR0].face);
        y2k_lb_ch(&lb, ':');
        y2k_lb_u32(&lb, context->render_targets[SVGA3D_RT_COLOR0].mipmap);
        y2k_lb_lit(&lb, " depth=");
        y2k_lb_u32(&lb, context->render_targets[SVGA3D_RT_DEPTH].sid);
        y2k_lb_ch(&lb, ':');
        y2k_lb_u32(&lb, context->render_targets[SVGA3D_RT_DEPTH].face);
        y2k_lb_ch(&lb, ':');
        y2k_lb_u32(&lb, context->render_targets[SVGA3D_RT_DEPTH].mipmap);
        y2k_lb_lit(&lb, " vs=");
        y2k_lb_u32(&lb, context->bound_shader[SVGA3D_SHADERTYPE_VS -
                                              SVGA3D_SHADERTYPE_MIN]);
        y2k_lb_lit(&lb, " ps=");
        y2k_lb_u32(&lb, context->bound_shader[SVGA3D_SHADERTYPE_PS -
                                              SVGA3D_SHADERTYPE_MIN]);
        y2k_lb_lit(&lb, " vb=");
        for (i = 0; i < stream_count; i++) {
            if (i != 0) {
                y2k_lb_ch(&lb, ',');
            }
            y2k_lb_u32(&lb, streams[i].surface_id);
            y2k_lb_ch(&lb, '@');
            y2k_lb_u32(&lb, streams[i].source_offset);
            y2k_lb_ch(&lb, '/');
            y2k_lb_u32(&lb, streams[i].stride);
        }
        y2k_lb_lit(&lb, " rng=");
        for (i = 0; i < range_count; i++) {
            if (i != 0) {
                y2k_lb_ch(&lb, ',');
            }
            y2k_lb_u32(&lb, ranges[i].primType);
            y2k_lb_ch(&lb, 'x');
            y2k_lb_u32(&lb, ranges[i].primitiveCount);
            if (ranges[i].indexWidth != 0) {
                y2k_lb_lit(&lb, "/idx=");
                y2k_lb_u32(&lb, ranges[i].indexArray.surfaceId);
                y2k_lb_ch(&lb, ':');
                y2k_lb_u32(&lb, ranges[i].indexWidth);
                y2k_lb_lit(&lb, ":b");
                y2k_lb_i32(&lb, ranges[i].indexBias);
            }
        }
        y2k_lb_lit(&lb, " el=");
        for (i = 0; i < vertex_decl_count; i++) {
            if (i != 0) {
                y2k_lb_ch(&lb, ',');
            }
            y2k_lb_u32(&lb, elements[i].stream);
            y2k_lb_ch(&lb, ':');
            y2k_lb_u32(&lb, elements[i].offset);
            y2k_lb_ch(&lb, ':');
            y2k_lb_u32(&lb, elements[i].type);
            y2k_lb_ch(&lb, ':');
            y2k_lb_u32(&lb, elements[i].usage);
            y2k_lb_ch(&lb, '.');
            y2k_lb_u32(&lb, elements[i].usage_index);
        }
        y2k_lb_ch(&lb, '\n');
        y2k_lb_flush(&lb);
        qemu_perf_stats_end(QEMU_PERF_VMVGA_D3D9_DRAW_TAIL_TRACE,
                            perf_tail_phase_start);
        y2kbox_diag_log_timer_end(Y2KBOX_LOG_SEC_DRAW, draw_log_t0);
    }
    qemu_perf_stats_end(QEMU_PERF_VMVGA_D3D9_DRAW_TAIL_TOTAL,
                        perf_tail_start);

    return success ? VMSVGA3D_D3D9_ACCEL_COMPLETE
                   : VMSVGA3D_D3D9_ACCEL_FAILED;
}

VMSVGA3DD3D9AccelResult vmsvga3d_d3d9_runtime_surface_copy(
    struct vmsvga_state_s *s, const SVGA3dCmdSurfaceCopy *command,
    const SVGA3dCopyBox *boxes, uint32_t box_count,
    const VMSVGA3DD3D9SurfaceCopyPlan *plan)
{
    struct vmsvga3d_state_s *state;
    VMSVGA3DSurface *source;
    VMSVGA3DSurface *destination;
    VMSVGA3DSurfaceImage *source_image;
    VMSVGA3DSurfaceImage *destination_image;
    VMSVGA3DD3D9TransferSurface source_info;
    VMSVGA3DD3D9TransferSurface destination_info;
    uint32_t source_level;
    uint32_t destination_level;
    uint32_t i;

    if (s == NULL || command == NULL || plan == NULL ||
        (box_count != 0 && boxes == NULL) ||
        plan->execution != VMSVGA3D_D3D9_EXECUTION_GPU_PREFERRED ||
        !vmsvga3d_dxvk_ready(s->dxvk)) {
        return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
    }

    state = s->svga3d;
    if (state == NULL || command->src.sid >= SVGA3D_MAX_SURFACE_IDS ||
        command->dest.sid >= SVGA3D_MAX_SURFACE_IDS) {
        return VMSVGA3D_D3D9_ACCEL_FAILED;
    }

    source = state->surfaces[command->src.sid];
    destination = state->surfaces[command->dest.sid];

    if (!vmsvga3d_dxvk_surface_level_index(source, &command->src,
                                           &source_image, &source_level) ||
        !vmsvga3d_dxvk_surface_level_index(destination, &command->dest,
                                           &destination_image,
                                           &destination_level) ||
        !vmsvga3d_d3d9_transfer_surface_info(s, source, &source_info) ||
        !vmsvga3d_d3d9_transfer_surface_info(s, destination,
                                             &destination_info)) {
        return VMSVGA3D_D3D9_ACCEL_FAILED;
    }

    if (vmsvga3d_video_yuv(source->format) ||
        vmsvga3d_video_yuv(destination->format)) {
        return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
    }

    if (source == destination) {
        return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
    }

    if (!destination_info.resident) {
        if (plan->create_destination_depth_target) {
            if (!vmsvga3d_dxvk_materialize_surface(
                    s, destination, VMSVGA3D_D3D9_RESOURCE_USE_DEPTH_TARGET,
                    false)) {
                return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
            }
        } else if (plan->create_destination_color_target) {
            if (!vmsvga3d_dxvk_materialize_surface(
                    s, destination, VMSVGA3D_D3D9_RESOURCE_USE_COLOR_TARGET,
                    true)) {
                return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
            }
        } else if (plan->create_destination_texture &&
                   !vmsvga3d_dxvk_materialize_texture(s, destination)) {
            return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
        }
    }

    if (!vmsvga3d_d3d9_transfer_surface_info(s, source, &source_info) ||
        !vmsvga3d_d3d9_transfer_surface_info(s, destination,
                                             &destination_info) ||
        !source_info.resident || !destination_info.resident) {
        return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
    }

    for (i = 0; i < box_count; i++) {
        size_t scratch_needed = 0;

        if (!vmsvga3d_surface_copy_box(source, source_image, destination,
                                       destination_image, &boxes[i], NULL, 0,
                                       false, &scratch_needed) ||
            scratch_needed != 0) {
            return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
        }
    }

    for (i = 0; i < box_count; i++) {
        SVGA3dCopyBox clipped;
        VMSVGA3DD3D9Rect source_rect;
        VMSVGA3DD3D9Rect destination_rect;
        const VMSVGA3DD3D9Rect *src_rect_ptr = NULL;
        const VMSVGA3DD3D9Rect *dst_rect_ptr = NULL;
        bool depth_copy =
            ((source_info.usage | destination_info.usage) &
             D3D9_USAGE_DEPTHSTENCIL) != 0;
        bool full_surface_copy;

        vmsvga3d_clip_surface_copy_box(&boxes[i], &source_image->size,
                                       &destination_image->size, &clipped);
        if (clipped.w == 0 || clipped.h == 0 || clipped.d == 0) {
            continue;
        }

        if (clipped.srcz != 0 || clipped.z != 0 || clipped.d != 1 ||
            source_image->size.depth != 1 || destination_image->size.depth != 1) {
            return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
        }

        full_surface_copy =
            clipped.srcx == 0 && clipped.srcy == 0 &&
            clipped.x == 0 && clipped.y == 0 &&
            clipped.w == source_image->size.width &&
            clipped.h == source_image->size.height &&
            clipped.w == destination_image->size.width &&
            clipped.h == destination_image->size.height;

        if (!(depth_copy && full_surface_copy)) {
            if (!vmsvga3d_dxvk_box_rect(clipped.srcx, clipped.srcy, clipped.w,
                                         clipped.h, &source_rect) ||
                !vmsvga3d_dxvk_box_rect(clipped.x, clipped.y, clipped.w,
                                         clipped.h, &destination_rect)) {
                return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
            }
            src_rect_ptr = &source_rect;
            dst_rect_ptr = &destination_rect;
        }

        if (!vmsvga3d_dxvk_surface_stretch_rect(
                s->dxvk, source->dxvk_surface, source_level, src_rect_ptr,
                destination->dxvk_surface, destination_level, dst_rect_ptr,
                depth_copy ? 0u /* D3DTEXF_NONE */ : plan->stretch_filter)) {
            return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
        }
    }

    for (i = 0; i < box_count; i++) {
        if (!vmsvga3d_surface_copy_box(source, source_image, destination,
                                       destination_image, &boxes[i], NULL, 0,
                                       true, NULL)) {
            if (!vmsvga3d_dxvk_readback_image(
                    s->dxvk, destination->dxvk_surface, destination->format, destination_level,
                    destination_image)) {
                return VMSVGA3D_D3D9_ACCEL_FAILED;
            }
            break;
        }
    }

    return VMSVGA3D_D3D9_ACCEL_COMPLETE;
}

VMSVGA3DD3D9AccelResult vmsvga3d_d3d9_runtime_resolve_copy(
    struct vmsvga_state_s *s, uint32_t destination_sid,
    uint32_t destination_subresource, uint32_t source_sid,
    uint32_t source_subresource, SVGA3dSurfaceFormat copy_format)
{
    struct vmsvga3d_state_s *state;
    VMSVGA3DSurface *source;
    VMSVGA3DSurface *destination;
    VMSVGA3DSurfaceImage *source_image;
    VMSVGA3DSurfaceImage *destination_image;
    VMSVGA3DD3D9TransferSurface source_info;
    VMSVGA3DD3D9TransferSurface destination_info;
    uint32_t source_format;
    uint32_t destination_format;
    uint32_t native_copy_format;

    if (s == NULL || !vmsvga3d_dxvk_ready(s->dxvk)) {
        return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
    }

    state = s->svga3d;
    if (state == NULL || source_sid >= SVGA3D_MAX_SURFACE_IDS ||
        destination_sid >= SVGA3D_MAX_SURFACE_IDS) {
        return VMSVGA3D_D3D9_ACCEL_FAILED;
    }

    source = state->surfaces[source_sid];
    destination = state->surfaces[destination_sid];
    if (source == NULL || destination == NULL || source == destination ||
        source->array_elements != 1 || destination->array_elements != 1 ||
        source_subresource >= source->mip_count ||
        destination_subresource >= destination->mip_count ||
        source_subresource != 0 || source->multisample_count <= 1 ||
        destination->multisample_count > 1) {
        return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
    }

    source_image = &source->mips[source_subresource];
    destination_image = &destination->mips[destination_subresource];
    if (source_image->size.depth != 1 || destination_image->size.depth != 1 ||
        source_image->size.width != destination_image->size.width ||
        source_image->size.height != destination_image->size.height) {
        return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
    }

    source_format = vmsvga3d_d3d9_surface_format(source->format);
    destination_format = vmsvga3d_d3d9_surface_format(destination->format);
    native_copy_format = vmsvga3d_d3d9_surface_format(copy_format);
    if (source_format == D3D9_FMT_UNKNOWN ||
        destination_format != source_format ||
        native_copy_format != source_format) {
        return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
    }

    /* A multisampled D3D9 target has no lossless CPU-shadow upload path.  It
     * must already contain native GPU contents (normally from CLEAR/DRAW).
     * materialize_surface(upload_cpu=true) therefore succeeds only when the
     * existing residency is compatible and fails safely otherwise. */
    if (!vmsvga3d_dxvk_materialize_surface(
            s, source, VMSVGA3D_D3D9_RESOURCE_USE_COLOR_TARGET, true) ||
        !vmsvga3d_dxvk_materialize_surface(
            s, destination, VMSVGA3D_D3D9_RESOURCE_USE_COLOR_TARGET, false) ||
        !vmsvga3d_d3d9_transfer_surface_info(s, source, &source_info) ||
        !vmsvga3d_d3d9_transfer_surface_info(s, destination,
                                             &destination_info) ||
        !source_info.resident || !destination_info.resident ||
        source_info.resource_type != VMSVGA3D_D3D9_HOST_RESOURCE_SURFACE ||
        (source_info.usage & D3D9_USAGE_RENDERTARGET) == 0 ||
        (destination_info.usage & D3D9_USAGE_RENDERTARGET) == 0) {
        return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
    }

    if (!vmsvga3d_dxvk_surface_stretch_rect(
            s->dxvk, source->dxvk_surface, source_subresource, NULL,
            destination->dxvk_surface, destination_subresource, NULL,
            0 /* D3DTEXF_NONE */)) {
        VMVGA_TRACE_LOCAL(
            VMVGA_TRACE_3D,
            "RESOLVE src=%u:%u samples=%u dst=%u:%u samples=%u format=%u "
            "backend=d3d9 result=FAIL",
            source_sid, source_subresource, source->multisample_count,
            destination_sid, destination_subresource,
            destination->multisample_count, copy_format);
        return VMSVGA3D_D3D9_ACCEL_FAILED;
    }

    VMVGA_TRACE_LOCAL(
        VMVGA_TRACE_3D,
        "RESOLVE src=%u:%u samples=%u dst=%u:%u samples=%u format=%u "
        "backend=d3d9 result=OK",
        source_sid, source_subresource, source->multisample_count,
        destination_sid, destination_subresource,
        destination->multisample_count, copy_format);
    return VMSVGA3D_D3D9_ACCEL_COMPLETE;
}

VMSVGA3DD3D9AccelResult vmsvga3d_d3d9_runtime_stretch_blt(
    struct vmsvga_state_s *s, const SVGA3dCmdSurfaceStretchBlt *command,
    const VMSVGA3DD3D9StretchBltPlan *plan)
{
    struct vmsvga3d_state_s *state;
    VMSVGA3DSurface *source;
    VMSVGA3DSurface *destination;
    VMSVGA3DSurfaceImage *source_image;
    VMSVGA3DSurfaceImage *destination_image;
    VMSVGA3DD3D9TransferSurface source_info;
    VMSVGA3DD3D9TransferSurface destination_info;
    SVGA3dBox source_box;
    SVGA3dBox destination_box;
    VMSVGA3DD3D9Rect source_rect;
    VMSVGA3DD3D9Rect destination_rect;
    uint32_t source_level;
    uint32_t destination_level;
    uint32_t cid;
    bool have_context = false;

    if (s == NULL || command == NULL || plan == NULL ||
        plan->execution != VMSVGA3D_D3D9_EXECUTION_GPU_PREFERRED ||
        !vmsvga3d_dxvk_ready(s->dxvk)) {
        return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
    }

    state = s->svga3d;
    if (state == NULL || command->src.sid >= SVGA3D_MAX_SURFACE_IDS ||
        command->dest.sid >= SVGA3D_MAX_SURFACE_IDS) {
        return VMSVGA3D_D3D9_ACCEL_FAILED;
    }

    if (plan->require_existing_context) {
        for (cid = 0; cid < SVGA3D_MAX_CONTEXT_IDS; cid++) {
            if (state->contexts[cid] != NULL) {
                have_context = true;
                break;
            }
        }
        if (!have_context) {
            return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
        }
    }

    source = state->surfaces[command->src.sid];
    destination = state->surfaces[command->dest.sid];

    if (!vmsvga3d_dxvk_surface_level_index(source, &command->src,
                                           &source_image, &source_level) ||
        !vmsvga3d_dxvk_surface_level_index(destination, &command->dest,
                                           &destination_image,
                                           &destination_level) ||
        !vmsvga3d_d3d9_transfer_surface_info(s, source, &source_info) ||
        !vmsvga3d_d3d9_transfer_surface_info(s, destination,
                                             &destination_info)) {
        return VMSVGA3D_D3D9_ACCEL_FAILED;
    }

    if (plan->create_source_texture && !source_info.resident &&
        !vmsvga3d_dxvk_materialize_texture(s, source)) {
        return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
    }

    /* StretchRect writes RGB pixels.  A YUV destination must use the
     * writable RGB representation so readback can convert to guest YUV. */
    if (vmsvga3d_video_yuv(destination->format)) {
        if (!vmsvga3d_dxvk_materialize_surface(
                s, destination, VMSVGA3D_D3D9_RESOURCE_USE_COLOR_TARGET,
                true)) {
            return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
        }
    } else if (plan->create_destination_texture && !destination_info.resident &&
               !vmsvga3d_dxvk_materialize_texture(s, destination)) {
        return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
    }

    if (!vmsvga3d_d3d9_transfer_surface_info(s, source, &source_info) ||
        !vmsvga3d_d3d9_transfer_surface_info(s, destination,
                                             &destination_info) ||
        !source_info.resident || !destination_info.resident) {
        return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
    }

    vmsvga3d_clip_surface_box(&command->boxSrc, &source_image->size,
                              &source_box);
    vmsvga3d_clip_surface_box(&command->boxDest, &destination_image->size,
                              &destination_box);

    if (source_box.w == 0 || source_box.h == 0 || source_box.d == 0 ||
        destination_box.w == 0 || destination_box.h == 0 ||
        destination_box.d == 0) {
        return VMSVGA3D_D3D9_ACCEL_COMPLETE;
    }

    if (source_box.z != 0 || destination_box.z != 0 || source_box.d != 1 ||
        destination_box.d != 1 || source_image->size.depth != 1 ||
        destination_image->size.depth != 1) {
        return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
    }

    if (source == destination && source_level == destination_level &&
        source_box.x == destination_box.x && source_box.y == destination_box.y &&
        source_box.w == destination_box.w && source_box.h == destination_box.h) {
        return VMSVGA3D_D3D9_ACCEL_COMPLETE;
    }

    if (!vmsvga3d_dxvk_box_rect(source_box.x, source_box.y, source_box.w,
                                 source_box.h, &source_rect) ||
        !vmsvga3d_dxvk_box_rect(destination_box.x, destination_box.y,
                                 destination_box.w, destination_box.h,
                                 &destination_rect)) {
        return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
    }

    {
        bool depth_copy =
            ((source_info.usage | destination_info.usage) &
             D3D9_USAGE_DEPTHSTENCIL) != 0;
        bool full_surface_copy =
            source_box.x == 0 && source_box.y == 0 &&
            destination_box.x == 0 && destination_box.y == 0 &&
            source_box.w == source_image->size.width &&
            source_box.h == source_image->size.height &&
            destination_box.w == destination_image->size.width &&
            destination_box.h == destination_image->size.height &&
            source_box.w == destination_box.w &&
            source_box.h == destination_box.h;
        const VMSVGA3DD3D9Rect *src_rect_ptr = &source_rect;
        const VMSVGA3DD3D9Rect *dst_rect_ptr = &destination_rect;
        uint32_t filter = plan->filter;

        if (depth_copy && full_surface_copy) {
            src_rect_ptr = NULL;
            dst_rect_ptr = NULL;
            filter = 0u; /* D3DTEXF_NONE */
        }

        if (!vmsvga3d_dxvk_surface_stretch_rect(
                s->dxvk, source->dxvk_surface, source_level, src_rect_ptr,
                destination->dxvk_surface, destination_level, dst_rect_ptr,
                filter)) {
            /* Adapter support is only a hint.  Retry a rejected native video
             * blit with the existing CPU conversion and RGB resource path. */
            if (!vmsvga3d_video_yuv(source->format) ||
                source_info.format !=
                    vmsvga3d_d3d9_surface_format(source->format) ||
                !vmsvga3d_dxvk_materialize_surface_ex(
                    s, source, VMSVGA3D_D3D9_RESOURCE_USE_TEXTURE, true,
                    false) ||
                !vmsvga3d_dxvk_surface_stretch_rect(
                    s->dxvk, source->dxvk_surface, source_level, src_rect_ptr,
                    destination->dxvk_surface, destination_level, dst_rect_ptr,
                    filter)) {
                return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
            }
        }
    }

    if (!vmsvga3d_dxvk_readback_image(s->dxvk, destination->dxvk_surface, destination->format,
                                       destination_level, destination_image)) {
        return VMSVGA3D_D3D9_ACCEL_FAILED;
    }

    return VMSVGA3D_D3D9_ACCEL_COMPLETE;
}

VMSVGA3DD3D9AccelResult vmsvga3d_d3d9_runtime_generate_mipmaps(
    struct vmsvga_state_s *s, struct vmsvga3d_surface_s *surface,
    SVGA3dTextureFilter filter)
{
    if (s == NULL || surface == NULL ||
        filter < SVGA3D_TEX_FILTER_MIN || filter >= SVGA3D_TEX_FILTER_MAX ||
        !vmsvga3d_dxvk_ready(s->dxvk)) {
        return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
    }

    if (vmsvga3d_dxvk_d3d11_surface_resident(surface->dxvk_surface)) {
        return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
    }

    if (!vmsvga3d_dxvk_materialize_texture(s, surface)) {
        return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
    }

    return vmsvga3d_dxvk_surface_generate_mipmaps(
               s->dxvk, surface->dxvk_surface, (uint32_t)filter)
               ? VMSVGA3D_D3D9_ACCEL_COMPLETE
               : VMSVGA3D_D3D9_ACCEL_FAILED;
}

static bool vmsvga3d_d3d9_clear_shadow_target(
    struct vmsvga_state_s *s, VMSVGA3DContext *context,
    SVGA3dRenderTargetType type, uint32_t color, float depth,
    uint32_t stencil, const SVGA3dRect *rects, uint32_t rect_count,
    bool execute, bool *skipped_multisample)
{
    SVGA3dSurfaceImageId *target;
    VMSVGA3DSurface *surface;

    if (s == NULL || s->svga3d == NULL || context == NULL ||
        skipped_multisample == NULL || type >= SVGA3D_RT_MAX) {
        return false;
    }

    target = &context->render_targets[type];
    if (target->sid == SVGA3D_INVALID_ID) {
        return true;
    }
    if (target->sid >= SVGA3D_MAX_SURFACE_IDS) {
        return false;
    }

    surface = s->svga3d->surfaces[target->sid];
    if (surface == NULL) {
        return false;
    }

    /* A single CPU shadow cannot represent per-sample MSAA contents.  The
     * native D3D9 target is authoritative for these clears and explicit
     * resolves move the result back to a single-sample surface. */
    if (surface->multisample_count > 1) {
        *skipped_multisample = true;
        return true;
    }

    return vmsvga3d_clear_target(s, context, type, color, depth, stencil,
                                 rects, rect_count, execute);
}

static bool vmsvga3d_d3d9_clear_shadow_non_msaa(
    struct vmsvga_state_s *s, uint32_t cid, SVGA3dClearFlag clear_flags,
    uint32_t color, float depth, uint32_t stencil, uint32_t rect_count,
    const SVGA3dRect *rects, bool execute, bool *skipped_multisample)
{
    VMSVGA3DContext *context;
    uint32_t type;
    bool valid = true;

    if (skipped_multisample == NULL ||
        (rect_count != 0 && rects == NULL)) {
        return false;
    }

    if (!execute) {
        *skipped_multisample = false;
    }
    context = vmsvga3d_context(s, cid);
    if (context == NULL) {
        return false;
    }

    if (clear_flags & SVGA3D_CLEAR_COLOR) {
        for (type = SVGA3D_RT_COLOR0;
             type <= SVGA3D_RT_COLOR7 && valid; type++) {
            valid = vmsvga3d_d3d9_clear_shadow_target(
                s, context, type, color, depth, stencil, rects, rect_count,
                execute, skipped_multisample);
        }
    }
    if (valid && (clear_flags & SVGA3D_CLEAR_DEPTH)) {
        valid = vmsvga3d_d3d9_clear_shadow_target(
            s, context, SVGA3D_RT_DEPTH, color, depth, stencil, rects,
            rect_count, execute, skipped_multisample);
    }
    if (valid && (clear_flags & SVGA3D_CLEAR_STENCIL)) {
        valid = vmsvga3d_d3d9_clear_shadow_target(
            s, context, SVGA3D_RT_STENCIL, color, depth, stencil, rects,
            rect_count, execute, skipped_multisample);
    }

    return valid;
}

VMSVGA3DD3D9AccelResult vmsvga3d_d3d9_runtime_clear(
    struct vmsvga_state_s *s, const SVGA3dCmdClear *command,
    const SVGA3dRect *rects, uint32_t rect_count,
    const VMSVGA3DD3D9ClearPlan *plan)
{
    struct vmsvga3d_state_s *state;
    VMSVGA3DContext *context;
    VMSVGA3DDxvkSurface *color_targets[8] = { 0 };
    uint32_t color_levels[8] = { 0 };
    VMSVGA3DDxvkSurface *depth_stencil = NULL;
    uint32_t depth_stencil_level = 0;
    VMSVGA3DD3D9Rect *d3d_rects = NULL;
    SVGA3dSurfaceImageId *depth_id = NULL;
    SVGA3dSurfaceImageId *stencil_id = NULL;
    VMSVGA3DSurface *surface;
    VMSVGA3DSurfaceImage *image;
    VMSVGA3DD3D9TransferSurface info;
    const struct svga3d_surface_desc *desc;
    SVGA3dClearFlag effective_clear_flags = command != NULL
                                                ? command->clearFlag
                                                : 0;
    uint32_t d3d_flags;
    uint32_t i;
    bool full_replace;
    bool skipped_multisample_shadow;

    if (s == NULL || command == NULL || plan == NULL ||
        (rect_count != 0 && rects == NULL) ||
        plan->execution != VMSVGA3D_D3D9_EXECUTION_GPU_PREFERRED ||
        !vmsvga3d_dxvk_ready(s->dxvk)) {
        return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
    }

    state = s->svga3d;
    context = vmsvga3d_context(s, command->cid);

    if (state == NULL || context == NULL) {
        return VMSVGA3D_D3D9_ACCEL_FAILED;
    }

    for (i = 0; i < 8; i++) {
        SVGA3dSurfaceImageId *target =
            &context->render_targets[SVGA3D_RT_COLOR0 + i];
        bool upload_cpu;

        if (target->sid == SVGA3D_INVALID_ID) {
            continue;
        }

        if (target->sid >= SVGA3D_MAX_SURFACE_IDS) {
            return VMSVGA3D_D3D9_ACCEL_FAILED;
        }

        surface = state->surfaces[target->sid];

        if (!vmsvga3d_dxvk_surface_level_index(surface, target, &image,
                                               &color_levels[i])) {
            return VMSVGA3D_D3D9_ACCEL_FAILED;
        }

        upload_cpu = (command->clearFlag & SVGA3D_CLEAR_COLOR) == 0 ||
                     rect_count != 0;

        {
            uint64_t perf_start_ns =
                qemu_perf_stats_begin(QEMU_PERF_VMVGA_CLEAR_MATERIALIZE);
            bool materialized = vmsvga3d_dxvk_materialize_surface(
                s, surface, VMSVGA3D_D3D9_RESOURCE_USE_COLOR_TARGET,
                upload_cpu);
            qemu_perf_stats_end(QEMU_PERF_VMVGA_CLEAR_MATERIALIZE,
                                perf_start_ns);
            if (!materialized) {
                return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
            }
        }

        color_targets[i] = surface->dxvk_surface;
    }

    if (color_targets[0] == NULL) {
        return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
    }

    if (command->clearFlag & SVGA3D_CLEAR_DEPTH) {
        depth_id = &context->render_targets[SVGA3D_RT_DEPTH];
    }

    if (command->clearFlag & SVGA3D_CLEAR_STENCIL) {
        stencil_id = &context->render_targets[SVGA3D_RT_STENCIL];
    }

    if (depth_id != NULL && stencil_id != NULL &&
        depth_id->sid != SVGA3D_INVALID_ID &&
        stencil_id->sid != SVGA3D_INVALID_ID &&
        (depth_id->sid != stencil_id->sid || depth_id->face != stencil_id->face ||
         depth_id->mipmap != stencil_id->mipmap)) {
        return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
    }

    if (depth_id != NULL && depth_id->sid == SVGA3D_INVALID_ID) {
        effective_clear_flags &= ~SVGA3D_CLEAR_DEPTH;
        depth_id = NULL;
    }

    if (stencil_id != NULL && stencil_id->sid == SVGA3D_INVALID_ID) {
        effective_clear_flags &= ~SVGA3D_CLEAR_STENCIL;
        stencil_id = NULL;
    }

    if (depth_id != NULL || stencil_id != NULL) {
        SVGA3dSurfaceImageId *target = depth_id != NULL ? depth_id : stencil_id;
        bool clear_depth = depth_id != NULL;
        bool clear_stencil = stencil_id != NULL;

        if (target->sid >= SVGA3D_MAX_SURFACE_IDS) {
            return VMSVGA3D_D3D9_ACCEL_FAILED;
        }

        surface = state->surfaces[target->sid];

        if (!vmsvga3d_dxvk_surface_level_index(surface, target, &image,
                                               &depth_stencil_level) ||
            !vmsvga3d_d3d9_transfer_surface_info(s, surface, &info)) {
            return VMSVGA3D_D3D9_ACCEL_FAILED;
        }

        desc = svga3dsurface_get_desc(surface->format);

        if (desc->format != surface->format) {
            return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
        }

        full_replace = rect_count == 0 &&
                       (!(desc->block_desc & SVGA3DBLOCKDESC_DEPTH) ||
                        clear_depth) &&
                       (!(desc->block_desc & SVGA3DBLOCKDESC_STENCIL) ||
                        clear_stencil);

        if ((!info.resident ||
             (info.usage & D3D9_USAGE_DEPTHSTENCIL) == 0) &&
            !full_replace) {
            return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
        }

        {
            uint64_t perf_start_ns =
                qemu_perf_stats_begin(QEMU_PERF_VMVGA_CLEAR_MATERIALIZE);
            bool materialized = vmsvga3d_dxvk_materialize_surface(
                s, surface, VMSVGA3D_D3D9_RESOURCE_USE_DEPTH_TARGET, false);
            qemu_perf_stats_end(QEMU_PERF_VMVGA_CLEAR_MATERIALIZE,
                                perf_start_ns);
            if (!materialized) {
                return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
            }
        }

        depth_stencil = surface->dxvk_surface;
    }

    if (rect_count != 0) {
        d3d_rects = g_try_new(VMSVGA3DD3D9Rect, rect_count);
        if (d3d_rects == NULL) {
            return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
        }

        for (i = 0; i < rect_count; i++) {
            uint64_t right = (uint64_t)rects[i].x + rects[i].w;
            uint64_t bottom = (uint64_t)rects[i].y + rects[i].h;

            if (rects[i].x > INT32_MAX || rects[i].y > INT32_MAX ||
                right > INT32_MAX || bottom > INT32_MAX) {
                g_free(d3d_rects);
                return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
            }
            vmsvga3d_d3d9_rect(&rects[i], &d3d_rects[i]);
        }
    }

    /* Validate bound targets and clear rects before touching the GPU, but
     * defer the CPU shadow pixel fill until the fallback path below.  All
     * bound color and depth/stencil targets are D3D9-resident and GPU-
     * authoritative here, so filling CPU shadow on a successful native clear
     * is wasted work. */
    if (!vmsvga3d_d3d9_clear_shadow_non_msaa(
            s, command->cid, command->clearFlag, command->color,
            command->depth, command->stencil, rect_count, rects, false,
            &skipped_multisample_shadow)) {
        g_free(d3d_rects);
        return VMSVGA3D_D3D9_ACCEL_FAILED;
    }

    d3d_flags = vmsvga3d_d3d9_clear_flags(effective_clear_flags);
    if (d3d_flags != 0) {
        uint64_t perf_start_ns =
            qemu_perf_stats_begin(QEMU_PERF_VMVGA_CLEAR_BACKEND);
        bool clear_ok = vmsvga3d_dxvk_clear(
            s->dxvk, color_targets, color_levels, depth_stencil,
            depth_stencil_level, d3d_rects, rect_count, &plan->clear_scissor,
            d3d_flags, plan->color, plan->depth, plan->stencil);
        qemu_perf_stats_end(QEMU_PERF_VMVGA_CLEAR_BACKEND, perf_start_ns);
        if (clear_ok) {
            g_free(d3d_rects);
            return VMSVGA3D_D3D9_ACCEL_COMPLETE;
        }
    }

    if (d3d_flags != 0) {
        /* A native clear can fail after temporarily changing D3D9 targets,
         * viewport or scissor state.  The DXVK-side target-cache invalidation
         * alone does not make the draw path replay guest state, so treat the
         * whole native context as suspect and force the next draw through the
         * pristine-state reset plus full legacy replay. */
        context->legacy_full_replay = true;
        state->active_legacy_context_id = SVGA3D_INVALID_ID;
    }

    if (skipped_multisample_shadow) {
        g_free(d3d_rects);
        return VMSVGA3D_D3D9_ACCEL_FAILED;
    }
    {
        uint64_t perf_start_ns =
            qemu_perf_stats_begin(QEMU_PERF_VMVGA_CLEAR_SHADOW);
        bool shadow_ok = vmsvga3d_d3d9_clear_shadow_non_msaa(
            s, command->cid, command->clearFlag, command->color,
            command->depth, command->stencil, rect_count, rects, true,
            &skipped_multisample_shadow);
        qemu_perf_stats_end(QEMU_PERF_VMVGA_CLEAR_SHADOW, perf_start_ns);
        if (!shadow_ok) {
            g_free(d3d_rects);
            return VMSVGA3D_D3D9_ACCEL_FAILED;
        }
    }
    {
        uint64_t perf_start_ns =
            qemu_perf_stats_begin(QEMU_PERF_VMVGA_CLEAR_CPU_SYNC);
        vmsvga3d_dxvk_sync_clear_targets_from_cpu(s, command->cid,
                                                  command->clearFlag);
        qemu_perf_stats_end(QEMU_PERF_VMVGA_CLEAR_CPU_SYNC, perf_start_ns);
    }
    g_free(d3d_rects);
    return VMSVGA3D_D3D9_ACCEL_COMPLETE;
}

VMSVGA3DD3D9AccelResult vmsvga3d_d3d9_runtime_present(
    struct vmsvga_state_s *s, const SVGA3dCmdPresent *command,
    const SVGA3dCopyRect *rects, uint32_t rect_count,
    const VMSVGA3DD3D9PresentPlan *plan)
{
    struct vmsvga3d_state_s *state;
    VMSVGA3DSurface *surface;
    VMSVGA3DSurfaceImage *image;
    VMSVGA3DD3D9TransferSurface info;
    const struct svga3d_surface_desc *desc = NULL;
    const SVGA3dCopyRect *present_rects = rects;
    uint32_t present_rect_count = rect_count;
    uint32_t i;

    if (s == NULL || command == NULL || plan == NULL ||
        plan->execution != VMSVGA3D_D3D9_EXECUTION_GPU_PREFERRED ||
        !vmsvga3d_dxvk_ready(s->dxvk) || !s->active_valid) {
        return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
    }

    state = s->svga3d;
    if (state == NULL || command->sid >= SVGA3D_MAX_SURFACE_IDS) {
        return VMSVGA3D_D3D9_ACCEL_FAILED;
    }

    surface = state->surfaces[command->sid];
    image = surface != NULL && surface->mip_count != 0 ? &surface->mips[0] : NULL;
    if (surface == NULL || image == NULL ||
        !vmsvga3d_d3d9_transfer_surface_info(s, surface, &info)) {
        return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
    }

    if (!vmsvga3d_present_format(surface, &desc)) {
        return info.resident ? VMSVGA3D_D3D9_ACCEL_FAILED
                             : VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
    }

    if (plan->destination_screen != 0 || plan->source_face != 0 ||
        plan->source_mipmap != 0 || !plan->use_surface_dma_readback ||
        !plan->update_screen_after_each_rect) {
        return VMSVGA3D_D3D9_ACCEL_FAILED;
    }

    if (present_rect_count == 0) {
        if (!plan->synthesize_full_screen_rect ||
            plan->effective_rect_count != 1) {
            return VMSVGA3D_D3D9_ACCEL_FAILED;
        }
        present_rects = &plan->full_screen_rect;
        present_rect_count = 1;
    } else if (present_rects == NULL ||
               plan->effective_rect_count != present_rect_count) {
        return VMSVGA3D_D3D9_ACCEL_FAILED;
    }

    if (!info.resident) {
        /* A CPU-only surface is already coherent and the existing PRESENT path is
         * cheaper than manufacturing a GPU resource solely to read it back. */
        return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
    }

    if (!vmsvga3d_dxvk_readback_image(s->dxvk, surface->dxvk_surface, surface->format, 0, image)) {
        /* Once a surface is GPU-resident its CPU shadow may be stale.  Never fall
         * through and display stale pixels after a failed GPU synchronization. */
        return VMSVGA3D_D3D9_ACCEL_FAILED;
    }

    for (i = 0; i < present_rect_count; i++) {
        if (!vmsvga3d_present_rect(s, surface, image, desc, &present_rects[i],
                                   false) ||
            !vmsvga3d_present_rect(s, surface, image, desc, &present_rects[i],
                                   true)) {
            return VMSVGA3D_D3D9_ACCEL_FAILED;
        }
    }

    return VMSVGA3D_D3D9_ACCEL_COMPLETE;
}

VMSVGA3DD3D9AccelResult vmsvga3d_d3d9_runtime_present_readback(
    struct vmsvga_state_s *s,
    const VMSVGA3DD3D9PresentReadbackPlan *plan)
{
    if (s == NULL || plan == NULL ||
        plan->execution != VMSVGA3D_D3D9_EXECUTION_GPU_PREFERRED ||
        !vmsvga3d_dxvk_ready(s->dxvk)) {
        return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
    }

    /* Our DXVK path never owns the visible scanout.  PRESENT synchronizes the
     * rendered surface into the CPU framebuffer before it reports completion,
     * so legacy PRESENT_READBACK has no additional GPU work to perform. */
    return VMSVGA3D_D3D9_ACCEL_COMPLETE;
}

VMSVGA3DD3D9AccelResult vmsvga3d_d3d9_runtime_surface_dma(
    struct vmsvga_state_s *s, const SVGA3dCmdSurfaceDMA *command,
    const SVGA3dCopyBox *boxes, uint32_t box_count, uint32_t maximum_offset,
    const VMSVGA3DD3D9DmaPlan *plan)
{
    struct vmsvga3d_state_s *state;
    VMSVGA3DSurface *surface;
    VMSVGA3DSurfaceImage *image;
    VMSVGA3DD3D9TransferSurface info;
    uint32_t level;
    uint32_t i;

    if (s == NULL || command == NULL || plan == NULL ||
        plan->execution != VMSVGA3D_D3D9_EXECUTION_GPU_PREFERRED ||
        plan->path != VMSVGA3D_D3D9_DMA_PATH_GPU_SURFACE ||
        !vmsvga3d_dxvk_ready(s->dxvk)) {
        return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
    }

    state = s->svga3d;
    if (state == NULL || command->host.sid >= SVGA3D_MAX_SURFACE_IDS) {
        return VMSVGA3D_D3D9_ACCEL_FAILED;
    }

    surface = state->surfaces[command->host.sid];
    if (!vmsvga3d_surface_image(surface, &command->host, &image) ||
        !vmsvga3d_d3d9_transfer_surface_info(s, surface, &info) ||
        image < surface->mips || image >= surface->mips + surface->mip_count) {
        return VMSVGA3D_D3D9_ACCEL_FAILED;
    }

    level = (uint32_t)(image - surface->mips);

    if (command->transfer == SVGA3D_WRITE_HOST_VRAM) {
        for (i = 0; i < box_count; i++) {
            if (!vmsvga3d_surface_dma_box(s, surface, image, &command->guest,
                                           command->transfer, &boxes[i],
                                           maximum_offset, true)) {
                return VMSVGA3D_D3D9_ACCEL_FAILED;
            }
        }
        if (!info.resident) {
            if (!vmsvga3d_dxvk_materialize_texture(s, surface)) {
                return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
            }
        } else if (!vmsvga3d_dxvk_upload_image(
                       s->dxvk, surface->dxvk_surface, surface->format, level, image)) {
            /* The CPU shadow already contains the guest write, so dropping a
             * failed GPU copy preserves a correct fallback path. */
            vmsvga3d_legacy_surface_evict(s, surface);
            if (vmsvga3d_video_yuv(surface->format) &&
                info.format == vmsvga3d_d3d9_surface_format(surface->format) &&
                vmsvga3d_dxvk_materialize_surface_ex(
                    s, surface, VMSVGA3D_D3D9_RESOURCE_USE_TEXTURE,
                    true, false)) {
                return VMSVGA3D_D3D9_ACCEL_COMPLETE;
            }
            return VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
        }
        return VMSVGA3D_D3D9_ACCEL_COMPLETE;
    }

    if (command->transfer == SVGA3D_READ_HOST_VRAM) {
        if (!info.resident ||
            !vmsvga3d_dxvk_readback_image(s->dxvk, surface->dxvk_surface, surface->format, level,
                                           image)) {
            return info.resident ? VMSVGA3D_D3D9_ACCEL_FAILED
                                 : VMSVGA3D_D3D9_ACCEL_UNAVAILABLE;
        }
        for (i = 0; i < box_count; i++) {
            if (!vmsvga3d_surface_dma_box(s, surface, image, &command->guest,
                                           command->transfer, &boxes[i],
                                           maximum_offset, true)) {
                return VMSVGA3D_D3D9_ACCEL_FAILED;
            }
        }
        return VMSVGA3D_D3D9_ACCEL_COMPLETE;
    }

    return VMSVGA3D_D3D9_ACCEL_FAILED;
}


void vmsvga3d_d3d9_runtime_sync_surface_from_cpu(
    struct vmsvga_state_s *s, struct vmsvga3d_surface_s *surface)
{
    vmsvga3d_dxvk_sync_surface_from_cpu(s, surface);
}

void vmsvga3d_d3d9_runtime_sync_clear_targets_from_cpu(
    struct vmsvga_state_s *s, uint32_t cid, SVGA3dClearFlag clear_flags)
{
    vmsvga3d_dxvk_sync_clear_targets_from_cpu(s, cid, clear_flags);
}

#endif /* VMSVGA3D_D3D9_RUNTIME_INTEGRATION */
