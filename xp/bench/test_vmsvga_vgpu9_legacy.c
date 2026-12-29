/*
 * Regression and randomized stress tests for legacy D3D8->D3D9 SVGA3D vgpu9
 * compatibility paths in hw/display/vmware_vga_vgpu9.c:
 *   1. Legacy vs_1_x / vs_2_0 matrix-op destination write-mask normalization
 *      (m4x3/m3x3 .xyzw -> .xyz, m3x2 -> .xy, m4x4/m3x4 0 -> .xyzw), tested
 *      against verbatim captured Pro Evolution Soccer 3 vertex shaders.
 *   2. Windows XP guest driver (vmx_fb.dll) D3D8 UBYTE4 1-byte offset bug
 *      repair in vmsvga3d_d3d9_vertex_layout(), ensuring DWORD-aligned,
 *      non-overlapping, in-stride D3DVERTEXELEMENT9 layouts.
 *
 * Includes hw/display/vmware_vga_vgpu9.c directly (without
 * VMSVGA3D_D3D9_RUNTIME_INTEGRATION) so the exact production functions are
 * exercised under std, ASan+UBSan, TSan, multi-seed stress, and Windows CI.
 */

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hw/display/vmware_vga_vgpu9.c"

static uint64_t g_seed = 0x1001ULL;
static uint32_t g_failures = 0;

#define CHECK(test_name, cond, fmt, ...)                                      \
    do {                                                                      \
        if (!(cond)) {                                                        \
            fprintf(stderr, "FAIL [%s]: " fmt "\n", (test_name),              \
                    ##__VA_ARGS__);                                           \
            g_failures++;                                                     \
        }                                                                     \
    } while (0)

static uint64_t xorshift64(uint64_t *state)
{
    uint64_t x = *state;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    *state = x;
    return x;
}

/*
 * Verbatim vertex shader bytecodes captured from Pro Evolution Soccer 3
 * (Direct3D 8, vs_1_1) via VMVGA-D3D9-SHADER diagnostics:
 *   - shid=34 (139 dwords): 3-decl stride=32 rigid geometry shader
 *   - shid=9  (209 dwords): 5-decl stride=48 3-bone skinned player shader
 *   - shid=11 (230 dwords): 5-decl stride=52 4-bone skinned player shader
 *   - shid=17 ( 81 dwords): 5-decl stride=48 skinned player shadow shader
 *   - shid=39 (227 dwords): 7-decl multi-stream morph-target player shader
 */
static const uint32_t k_pes3_vs_shid34[139] = {
    0xfffe0101u, 0x0000001fu, 0x80000000u, 0x900f0000u, 0x0000001fu, 0x80000001u,
    0x900f0001u, 0x0000001fu, 0x80000002u, 0x900f0002u, 0x00000014u, 0xc00f0000u,
    0x90e40000u, 0xa0e40003u, 0x00000015u, 0x800f000bu, 0x90e40000u, 0xa0e40000u,
    0x00000001u, 0x8008000bu, 0x90ff0000u, 0x00000017u, 0x800f000au, 0x90e40001u,
    0xa0e40000u, 0x00000009u, 0x80040009u, 0x80e4000bu, 0xa0e40044u, 0x00000004u,
    0xc00f0001u, 0x80aa0009u, 0xa0000045u, 0xa0550045u, 0x00000008u, 0x80010008u,
    0x80e4000au, 0xa0e40053u, 0x0000000bu, 0x80010008u, 0x80000008u, 0xa0000039u,
    0x00000005u, 0x800f0007u, 0x80000008u, 0xa0e40054u, 0x00000002u, 0x800f0005u,
    0xa0e40042u, 0x81e4000bu, 0x00000008u, 0x80010008u, 0x80e40005u, 0x80e40005u,
    0x00000007u, 0x80010008u, 0x80000008u, 0x00000004u, 0x80070006u, 0x80e40005u,
    0x80000008u, 0xa0e40053u, 0x00000008u, 0x80010008u, 0x80e40006u, 0x80e40006u,
    0x00000007u, 0x80010008u, 0x80000008u, 0x00000005u, 0x80070006u, 0x80a40006u,
    0x80000008u, 0x00000008u, 0x80010008u, 0x80e4000au, 0xa0e40053u, 0x00000008u,
    0x80020008u, 0x80e4000au, 0x80e40006u, 0x00000001u, 0x80080008u, 0xa0ff004bu,
    0x00000010u, 0x800f0008u, 0x80e40008u, 0x00000001u, 0x80010004u, 0x80aa0008u,
    0x00000008u, 0x80010008u, 0x80e4000au, 0xa0e40055u, 0x0000000bu, 0x80010008u,
    0x80000008u, 0xa0000039u, 0x00000004u, 0x800f0007u, 0x80000008u, 0xa0e40056u,
    0x80e40007u, 0x00000008u, 0x80010008u, 0x80e4000au, 0xa0e40057u, 0x0000000bu,
    0x80010008u, 0x80000008u, 0xa0000039u, 0x00000004u, 0x800f0007u, 0x80000008u,
    0xa0e40058u, 0x80e40007u, 0x00000001u, 0x800f0003u, 0xa0e40048u, 0x00000005u,
    0x800f0003u, 0x80e40003u, 0xa0e40049u, 0x00000004u, 0xd0070000u, 0x80e40007u,
    0xa0e4004au, 0x80e40003u, 0x00000001u, 0xd0080000u, 0xa0ff004au, 0x00000005u,
    0xd00f0001u, 0x80000004u, 0xa0e4004bu, 0x00000001u, 0xe0030000u, 0x90e40002u,
    0x0000ffffu,
};

static const uint32_t k_pes3_vs_shid9[209] = {
    0xfffe0101u, 0x0000001fu, 0x80000000u, 0x900f0000u, 0x0000001fu, 0x80000001u,
    0x900f0001u, 0x0000001fu, 0x80000002u, 0x900f0002u, 0x0000001fu, 0x80000003u,
    0x900f0003u, 0x0000001fu, 0x80000004u, 0x900f0004u, 0x00000001u, 0xb0010000u,
    0x90000002u, 0x00000015u, 0x800f000bu, 0x90e40000u, 0xa0e42000u, 0x00000005u,
    0x8007000bu, 0x80a4000bu, 0x90000001u, 0x00000017u, 0x800f0009u, 0x90e40003u,
    0xa0e42000u, 0x00000005u, 0x80070009u, 0x80a40009u, 0x90000001u, 0x00000001u,
    0xb0010000u, 0x90550002u, 0x00000015u, 0x800f000au, 0x90e40000u, 0xa0e42000u,
    0x00000004u, 0x8007000bu, 0x80a4000au, 0x90550001u, 0x80a4000bu, 0x00000017u,
    0x800f000au, 0x90e40003u, 0xa0e42000u, 0x00000004u, 0x80070009u, 0x80a4000au,
    0x90550001u, 0x80a40009u, 0x00000001u, 0xb0010000u, 0x90aa0002u, 0x00000015u,
    0x800f000au, 0x90e40000u, 0xa0e42000u, 0x00000004u, 0x8007000bu, 0x80a4000au,
    0x90aa0001u, 0x80a4000bu, 0x00000017u, 0x800f000au, 0x90e40003u, 0xa0e42000u,
    0x00000004u, 0x80070009u, 0x80a4000au, 0x90aa0001u, 0x80a40009u, 0x00000001u,
    0x8008000bu, 0x90ff0000u, 0x00000001u, 0x8008000bu, 0x90ff0000u, 0x00000014u,
    0x800f0008u, 0x80e4000bu, 0xa0e4003au, 0x00000017u, 0x800f0007u, 0x80e40009u,
    0xa0e4003au, 0x00000014u, 0xc00f0000u, 0x80e40008u, 0xa0e4003eu, 0x00000009u,
    0x80040006u, 0x80e40008u, 0xa0e40044u, 0x00000004u, 0xc00f0001u, 0x80aa0006u,
    0xa0000045u, 0xa0550045u, 0x00000008u, 0x80010005u, 0x80e40007u, 0xa0e40053u,
    0x0000000bu, 0x80010005u, 0x80000005u, 0xa0000039u, 0x00000005u, 0x800f0004u,
    0x80000005u, 0xa0e40054u, 0x00000002u, 0x800f0002u, 0xa0e40042u, 0x81e40008u,
    0x00000008u, 0x80010005u, 0x80e40002u, 0x80e40002u, 0x00000007u, 0x80010005u,
    0x80000005u, 0x00000004u, 0x80070003u, 0x80e40002u, 0x80000005u, 0xa0e40053u,
    0x00000008u, 0x80010005u, 0x80e40003u, 0x80e40003u, 0x00000007u, 0x80010005u,
    0x80000005u, 0x00000005u, 0x80070003u, 0x80a40003u, 0x80000005u, 0x00000008u,
    0x80010005u, 0x80e40007u, 0xa0e40053u, 0x00000008u, 0x80020005u, 0x80e40007u,
    0x80e40003u, 0x00000001u, 0x80080005u, 0xa0ff004bu, 0x00000010u, 0x800f0005u,
    0x80e40005u, 0x00000001u, 0x80010001u, 0x80aa0005u, 0x00000008u, 0x80010005u,
    0x80e40007u, 0xa0e40055u, 0x0000000bu, 0x80010005u, 0x80000005u, 0xa0000039u,
    0x00000004u, 0x800f0004u, 0x80000005u, 0xa0e40056u, 0x80e40004u, 0x00000008u,
    0x80010005u, 0x80e40007u, 0xa0e40057u, 0x0000000bu, 0x80010005u, 0x80000005u,
    0xa0000039u, 0x00000004u, 0x800f0004u, 0x80000005u, 0xa0e40058u, 0x80e40004u,
    0x00000001u, 0x800f0000u, 0xa0e40048u, 0x00000005u, 0x800f0000u, 0x80e40000u,
    0xa0e40049u, 0x00000004u, 0xd0070000u, 0x80e40004u, 0xa0e4004au, 0x80e40000u,
    0x00000001u, 0xd0080000u, 0xa0ff004au, 0x00000005u, 0xd00f0001u, 0x80000001u,
    0xa0e4004bu, 0x00000001u, 0xe0030000u, 0x90e40004u, 0x0000ffffu,
};

static const uint32_t k_pes3_vs_shid11[230] = {
    0xfffe0101u, 0x0000001fu, 0x80000000u, 0x900f0000u, 0x0000001fu, 0x80000001u,
    0x900f0001u, 0x0000001fu, 0x80000002u, 0x900f0002u, 0x0000001fu, 0x80000003u,
    0x900f0003u, 0x0000001fu, 0x80000004u, 0x900f0004u, 0x00000001u, 0xb0010000u,
    0x90000002u, 0x00000015u, 0x800f000bu, 0x90e40000u, 0xa0e42000u, 0x00000005u,
    0x8007000bu, 0x80a4000bu, 0x90000001u, 0x00000017u, 0x800f0009u, 0x90e40003u,
    0xa0e42000u, 0x00000005u, 0x80070009u, 0x80a40009u, 0x90000001u, 0x00000001u,
    0xb0010000u, 0x90550002u, 0x00000015u, 0x800f000au, 0x90e40000u, 0xa0e42000u,
    0x00000004u, 0x8007000bu, 0x80a4000au, 0x90550001u, 0x80a4000bu, 0x00000017u,
    0x800f000au, 0x90e40003u, 0xa0e42000u, 0x00000004u, 0x80070009u, 0x80a4000au,
    0x90550001u, 0x80a40009u, 0x00000001u, 0xb0010000u, 0x90aa0002u, 0x00000015u,
    0x800f000au, 0x90e40000u, 0xa0e42000u, 0x00000004u, 0x8007000bu, 0x80a4000au,
    0x90aa0001u, 0x80a4000bu, 0x00000017u, 0x800f000au, 0x90e40003u, 0xa0e42000u,
    0x00000004u, 0x80070009u, 0x80a4000au, 0x90aa0001u, 0x80a40009u, 0x00000001u,
    0xb0010000u, 0x90ff0002u, 0x00000015u, 0x800f000au, 0x90e40000u, 0xa0e42000u,
    0x00000004u, 0x8007000bu, 0x80a4000au, 0x90ff0001u, 0x80a4000bu, 0x00000017u,
    0x800f000au, 0x90e40003u, 0xa0e42000u, 0x00000004u, 0x80070009u, 0x80a4000au,
    0x90ff0001u, 0x80a40009u, 0x00000001u, 0x8008000bu, 0x90ff0000u, 0x00000001u,
    0x8008000bu, 0x90ff0000u, 0x00000014u, 0x800f0008u, 0x80e4000bu, 0xa0e4003au,
    0x00000017u, 0x800f0007u, 0x80e40009u, 0xa0e4003au, 0x00000014u, 0xc00f0000u,
    0x80e40008u, 0xa0e4003eu, 0x00000009u, 0x80040006u, 0x80e40008u, 0xa0e40044u,
    0x00000004u, 0xc00f0001u, 0x80aa0006u, 0xa0000045u, 0xa0550045u, 0x00000008u,
    0x80010005u, 0x80e40007u, 0xa0e40053u, 0x0000000bu, 0x80010005u, 0x80000005u,
    0xa0000039u, 0x00000005u, 0x800f0004u, 0x80000005u, 0xa0e40054u, 0x00000002u,
    0x800f0002u, 0xa0e40042u, 0x81e40008u, 0x00000008u, 0x80010005u, 0x80e40002u,
    0x80e40002u, 0x00000007u, 0x80010005u, 0x80000005u, 0x00000004u, 0x80070003u,
    0x80e40002u, 0x80000005u, 0xa0e40053u, 0x00000008u, 0x80010005u, 0x80e40003u,
    0x80e40003u, 0x00000007u, 0x80010005u, 0x80000005u, 0x00000005u, 0x80070003u,
    0x80a40003u, 0x80000005u, 0x00000008u, 0x80010005u, 0x80e40007u, 0xa0e40053u,
    0x00000008u, 0x80020005u, 0x80e40007u, 0x80e40003u, 0x00000001u, 0x80080005u,
    0xa0ff004bu, 0x00000010u, 0x800f0005u, 0x80e40005u, 0x00000001u, 0x80010001u,
    0x80aa0005u, 0x00000008u, 0x80010005u, 0x80e40007u, 0xa0e40055u, 0x0000000bu,
    0x80010005u, 0x80000005u, 0xa0000039u, 0x00000004u, 0x800f0004u, 0x80000005u,
    0xa0e40056u, 0x80e40004u, 0x00000008u, 0x80010005u, 0x80e40007u, 0xa0e40057u,
    0x0000000bu, 0x80010005u, 0x80000005u, 0xa0000039u, 0x00000004u, 0x800f0004u,
    0x80000005u, 0xa0e40058u, 0x80e40004u, 0x00000001u, 0x800f0000u, 0xa0e40048u,
    0x00000005u, 0x800f0000u, 0x80e40000u, 0xa0e40049u, 0x00000004u, 0xd0070000u,
    0x80e40004u, 0xa0e4004au, 0x80e40000u, 0x00000001u, 0xd0080000u, 0xa0ff004au,
    0x00000005u, 0xd00f0001u, 0x80000001u, 0xa0e4004bu, 0x00000001u, 0xe0030000u,
    0x90e40004u, 0x0000ffffu,
};

static const uint32_t k_pes3_vs_shid17[81] = {
    0xfffe0101u, 0x0000001fu, 0x80000000u, 0x900f0000u, 0x0000001fu, 0x80000001u,
    0x900f0001u, 0x0000001fu, 0x80000002u, 0x900f0002u, 0x0000001fu, 0x80000003u,
    0x900f0003u, 0x0000001fu, 0x80000004u, 0x900f0004u, 0x00000001u, 0xb0010000u,
    0x90000002u, 0x00000015u, 0x800f000bu, 0x90e40000u, 0xa0e42000u, 0x00000005u,
    0x8007000bu, 0x80a4000bu, 0x90000001u, 0x00000001u, 0xb0010000u, 0x90550002u,
    0x00000015u, 0x800f000au, 0x90e40000u, 0xa0e42000u, 0x00000004u, 0x8007000bu,
    0x80a4000au, 0x90550001u, 0x80a4000bu, 0x00000001u, 0xb0010000u, 0x90aa0002u,
    0x00000015u, 0x800f000au, 0x90e40000u, 0xa0e42000u, 0x00000004u, 0x8007000bu,
    0x80a4000au, 0x90aa0001u, 0x80a4000bu, 0x00000001u, 0x8008000bu, 0x90ff0000u,
    0x00000001u, 0x8008000bu, 0x90ff0000u, 0x00000014u, 0x800f0009u, 0x80e4000bu,
    0xa0e4003au, 0x00000014u, 0xc00f0000u, 0x80e40009u, 0xa0e4003eu, 0x00000009u,
    0x80040008u, 0x80e40009u, 0xa0e40044u, 0x00000004u, 0xc00f0001u, 0x80aa0008u,
    0xa0000045u, 0xa0550045u, 0x00000001u, 0xd00f0000u, 0x90ff0000u, 0x00000001u,
    0xe0030000u, 0x90e40004u, 0x0000ffffu,
};

static const uint32_t k_pes3_vs_shid39[227] = {
    0xfffe0101u, 0x0000001fu, 0x80000000u, 0x900f0000u, 0x0000001fu, 0x80000001u,
    0x900f0001u, 0x0000001fu, 0x80000002u, 0x900f0002u, 0x0000001fu, 0x80000003u,
    0x900f0003u, 0x0000001fu, 0x80000004u, 0x900f0004u, 0x0000001fu, 0x8000000au,
    0x900f0005u, 0x0000001fu, 0x8001000au, 0x900f0006u, 0x00000001u, 0x800f000bu,
    0x90e40000u, 0x00000004u, 0x8007000bu, 0x90e40005u, 0xa0000051u, 0x80e4000bu,
    0x00000004u, 0x8007000bu, 0x90e40006u, 0xa0550051u, 0x80e4000bu, 0x00000001u,
    0xb0010000u, 0x90000002u, 0x00000015u, 0x800f000au, 0x80e4000bu, 0xa0e42000u,
    0x00000005u, 0x8007000au, 0x80a4000au, 0x90000001u, 0x00000017u, 0x800f0008u,
    0x90e40003u, 0xa0e42000u, 0x00000005u, 0x80070008u, 0x80a40008u, 0x90000001u,
    0x00000001u, 0xb0010000u, 0x90550002u, 0x00000015u, 0x800f0009u, 0x80e4000bu,
    0xa0e42000u, 0x00000004u, 0x8007000au, 0x80a40009u, 0x90550001u, 0x80a4000au,
    0x00000017u, 0x800f0009u, 0x90e40003u, 0xa0e42000u, 0x00000004u, 0x80070008u,
    0x80a40009u, 0x90550001u, 0x80a40008u, 0x00000001u, 0xb0010000u, 0x90aa0002u,
    0x00000015u, 0x800f0009u, 0x80e4000bu, 0xa0e42000u, 0x00000004u, 0x8007000au,
    0x80a40009u, 0x90aa0001u, 0x80a4000au, 0x00000017u, 0x800f0009u, 0x90e40003u,
    0xa0e42000u, 0x00000004u, 0x80070008u, 0x80a40009u, 0x90aa0001u, 0x80a40008u,
    0x00000001u, 0x8008000au, 0x90ff0000u, 0x00000001u, 0x8008000au, 0x90ff0000u,
    0x00000014u, 0x800f0007u, 0x80e4000au, 0xa0e4003au, 0x00000017u, 0x800f0006u,
    0x80e40008u, 0xa0e4003au, 0x00000014u, 0xc00f0000u, 0x80e40007u, 0xa0e4003eu,
    0x00000009u, 0x80040005u, 0x80e40007u, 0xa0e40044u, 0x00000004u, 0xc00f0001u,
    0x80aa0005u, 0xa0000045u, 0xa0550045u, 0x00000008u, 0x80010004u, 0x80e40006u,
    0xa0e40053u, 0x0000000bu, 0x80010004u, 0x80000004u, 0xa0000039u, 0x00000005u,
    0x800f0003u, 0x80000004u, 0xa0e40054u, 0x00000002u, 0x800f0001u, 0xa0e40042u,
    0x81e40007u, 0x00000008u, 0x80010004u, 0x80e40001u, 0x80e40001u, 0x00000007u,
    0x80010004u, 0x80000004u, 0x00000004u, 0x80070002u, 0x80e40001u, 0x80000004u,
    0xa0e40053u, 0x00000008u, 0x80010004u, 0x80e40002u, 0x80e40002u, 0x00000007u,
    0x80010004u, 0x80000004u, 0x00000005u, 0x80070002u, 0x80a40002u, 0x80000004u,
    0x00000008u, 0x80010004u, 0x80e40006u, 0xa0e40053u, 0x00000008u, 0x80020004u,
    0x80e40006u, 0x80e40002u, 0x00000001u, 0x80080004u, 0xa0ff004bu, 0x00000010u,
    0x800f0004u, 0x80e40004u, 0x00000001u, 0x80010000u, 0x80aa0004u, 0x00000008u,
    0x80010004u, 0x80e40006u, 0xa0e40055u, 0x0000000bu, 0x80010004u, 0x80000004u,
    0xa0000039u, 0x00000004u, 0x800f0003u, 0x80000004u, 0xa0e40056u, 0x80e40003u,
    0x00000008u, 0x80010004u, 0x80e40006u, 0xa0e40057u, 0x0000000bu, 0x80010004u,
    0x80000004u, 0xa0000039u, 0x00000004u, 0x800f0003u, 0x80000004u, 0xa0e40058u,
    0x80e40003u, 0x00000001u, 0x800f0009u, 0xa0e40048u, 0x00000005u, 0x800f0009u,
    0x80e40009u, 0xa0e40049u, 0x00000004u, 0xd0070000u, 0x80e40003u, 0xa0e4004au,
    0x80e40009u, 0x00000001u, 0xd0080000u, 0xa0ff004au, 0x00000001u, 0xd00f0001u,
    0xa0000039u, 0x00000001u, 0xe0030000u, 0x90e40004u, 0x0000ffffu,
};

/* Verbatim NFSHP2 car-body vs_1_1 shader shid=108 (m3x3 r3, r3, c5 alias). */
static const uint32_t k_nfshp2_vs_shid108[189] = {
    0xfffe0101u, 0x0000001fu, 0x80000000u, 0x900f0000u, 0x0000001fu, 0x80000001u,
    0x900f0001u, 0x0000001fu, 0x80000002u, 0x900f0002u, 0x0000001fu, 0x80000003u,
    0x900f0003u, 0x0000001fu, 0x80000004u, 0x900f0004u, 0x00000014u, 0x800f0000u,
    0x90e40000u, 0xa0e40001u, 0x00000001u, 0xc00f0000u, 0x80e40000u, 0x00000005u,
    0x80080001u, 0xa0ff0000u, 0x80ff0000u, 0x0000000eu, 0xc0010001u, 0x81e40001u,
    0x00000001u, 0x800f000au, 0x90e40000u, 0x00000001u, 0x8008000au, 0xa000000du,
    0x00000001u, 0xe00f0000u, 0x90e40004u, 0x00000001u, 0xe00f0002u, 0x90e40004u,
    0x00000001u, 0x800f0003u, 0x90e40002u, 0x00000001u, 0x80080003u, 0xa000000du,
    0x00000001u, 0x800f000bu, 0x80e40003u, 0x00000002u, 0x800f0000u, 0x80e4000au,
    0xa1e40022u, 0x00000005u, 0x800f0000u, 0x80e40000u, 0xa0ff001eu, 0x00000002u,
    0x800f0003u, 0x80e40003u, 0x80e40000u, 0x00000008u, 0x80080003u, 0x80e40003u,
    0x80e40003u, 0x00000007u, 0x80080003u, 0x80ff0003u, 0x00000005u, 0x800f0003u,
    0x80e40003u, 0x80ff0003u, 0x00000017u, 0x800f0003u, 0x80e40003u, 0xa0e40005u,
    0x00000005u, 0x800f0003u, 0x80e40003u, 0xa0e40021u, 0x00000004u, 0x80030000u,
    0x80540003u, 0xa0540020u, 0xa0fe0020u, 0x00000002u, 0x80030000u, 0xa0aa001eu,
    0x81540000u, 0x00000001u, 0xe0030001u, 0x80540000u, 0x00000014u, 0x800f0009u,
    0x80e4000au, 0xa0e40009u, 0x00000017u, 0x800f0008u, 0x80e4000bu, 0xa0e40009u,
    0x00000002u, 0x800f0003u, 0xa0e40023u, 0x81e40009u, 0x00000002u, 0x800f0004u,
    0xa0e40024u, 0x81e40009u, 0x00000008u, 0x80080003u, 0x80e40003u, 0x80e40003u,
    0x00000007u, 0x80080003u, 0x80ff0003u, 0x00000005u, 0x800f0003u, 0x80e40003u,
    0x80ff0003u, 0x00000008u, 0x80080004u, 0x80e40004u, 0x80e40004u, 0x00000007u,
    0x80080004u, 0x80ff0004u, 0x00000005u, 0x800f0004u, 0x80e40004u, 0x80ff0004u,
    0x00000002u, 0x800f0005u, 0x80e40003u, 0x80e40004u, 0x00000008u, 0x80080005u,
    0x80e40005u, 0x80e40005u, 0x00000007u, 0x80080005u, 0x80ff0005u, 0x00000005u,
    0x800f0005u, 0x80e40005u, 0x80ff0005u, 0x00000008u, 0x80080008u, 0x80e40008u,
    0x80e40008u, 0x00000007u, 0x80080008u, 0x80ff0008u, 0x00000005u, 0x800f0008u,
    0x80e40008u, 0x80ff0008u, 0x00000008u, 0x800f0007u, 0x80e40008u, 0x80e40005u,
    0x00000001u, 0x80010008u, 0xa0aa001eu, 0x00000001u, 0x80020008u, 0x80550007u,
    0x00000001u, 0x80080008u, 0xa055001fu, 0x00000010u, 0x800f0008u, 0x80e40008u,
    0x0000000bu, 0x800f0007u, 0xa000001eu, 0x80aa0008u, 0x00000005u, 0xd0070001u,
    0x80e40007u, 0xa0e40027u, 0x00000001u, 0xd0080001u, 0xa000001fu, 0x00000001u,
    0xd00f0000u, 0x90e40003u, 0x0000ffffu,
};

/*
 * Independent strict D3D9 vs_1_x / vs_2_0 bytecode validator modeled on
 * Microsoft d3d9.dll CVShaderValidator10 rules relevant to legacy D3D8
 * shaders (version header, dcl presence, address/rastout/matrix write masks,
 * scalar-source replicate swizzles, and clean END termination).
 */
static bool validate_d3d9_vs_bytecode(const uint32_t *code, uint32_t dwords,
                                      const char **reason_out)
{
    uint32_t pos = 1u;
    uint32_t major;
    uint32_t dcl_mask = 0u;
    bool saw_non_dcl = false;
    bool saw_end = false;

    if (reason_out != NULL) {
        *reason_out = "ok";
    }
    if (code == NULL || dwords < 2u) {
        if (reason_out != NULL) {
            *reason_out = "too-short";
        }
        return false;
    }
    if ((code[0] >> 16) != D3D9_SHADER_VS_TYPE) {
        if (reason_out != NULL) {
            *reason_out = "not-vs";
        }
        return false;
    }
    major = (code[0] >> 8) & 0xFFu;
    if (major < 1u || major > 2u) {
        if (reason_out != NULL) {
            *reason_out = "unexpected-major";
        }
        return false;
    }

    while (pos < dwords) {
        uint32_t inst = code[pos];
        uint32_t op = inst & 0xFFFFu;
        uint32_t param_count;
        uint32_t k;

        if (op == D3D9_SHADER_OP_END) {
            saw_end = true;
            pos++;
            break;
        }
        if (op == D3D9_SHADER_OP_COMMENT) {
            uint32_t len = (inst >> 16) & 0x7FFFu;
            if (pos + 1u + len > dwords) {
                if (reason_out != NULL) {
                    *reason_out = "comment-overflow";
                }
                return false;
            }
            pos += 1u + len;
            continue;
        }

        if (major >= 2u) {
            param_count = (inst & D3D9_SHADER_INST_SIZE_MASK) >> 24;
            if (pos + 1u + param_count > dwords) {
                if (reason_out != NULL) {
                    *reason_out = "sm2-param-overflow";
                }
                return false;
            }
        } else {
            param_count = 0u;
            while (pos + 1u + param_count < dwords &&
                   (code[pos + 1u + param_count] & D3D9_SHADER_PARAM_BIT) != 0u) {
                param_count++;
            }
        }

        if (op == D3D9_SHADER_OP_DEF || op == D3D9_SHADER_OP_DEFI ||
            op == D3D9_SHADER_OP_DEFB) {
            pos += 1u + param_count;
            continue;
        }

        if (op == D3D9_SHADER_OP_DCL) {
            uint32_t dest;
            if (saw_non_dcl || param_count < 2u) {
                if (reason_out != NULL) {
                    *reason_out = "bad-dcl";
                }
                return false;
            }
            dest = code[pos + 2u];
            if (vmsvga3d_d3d9_shader_reg_type(dest) == D3D9_SHADER_REG_INPUT) {
                uint32_t reg = dest & 0x7FFu;
                if (reg >= D3D9_SHADER_MAX_VS_INPUTS ||
                    (dest & D3D9_SHADER_WRITEMASK_MASK) == 0u) {
                    if (reason_out != NULL) {
                        *reason_out = "bad-dcl-input";
                    }
                    return false;
                }
                dcl_mask |= 1u << reg;
            }
            pos += 1u + param_count;
            continue;
        }

        saw_non_dcl = true;

        for (k = 0; k < param_count; k++) {
            uint32_t tok = code[pos + 1u + k];
            uint32_t reg_type = vmsvga3d_d3d9_shader_reg_type(tok);
            uint32_t reg_num = tok & 0x7FFu;

            if (k == 0u) {
                uint32_t mask = tok & D3D9_SHADER_WRITEMASK_MASK;

                if (major == 1u && reg_type == D3D9_SHADER_REG_ADDR &&
                    mask != D3D9_SHADER_WRITEMASK_X) {
                    if (reason_out != NULL) {
                        *reason_out = "addr-writemask";
                    }
                    return false;
                }
                if (reg_type == D3D9_SHADER_REG_RASTOUT &&
                    (reg_num == D3D9_SHADER_RASTOUT_FOG ||
                     reg_num == D3D9_SHADER_RASTOUT_PTS) &&
                    mask != D3D9_SHADER_WRITEMASK_ALL) {
                    if (reason_out != NULL) {
                        *reason_out = "rastout-writemask";
                    }
                    return false;
                }
                if ((op == D3D9_SHADER_OP_M4X3 || op == D3D9_SHADER_OP_M3X3) &&
                    mask != D3D9_SHADER_WRITEMASK_XYZ) {
                    if (reason_out != NULL) {
                        *reason_out = "m4x3-m3x3-writemask";
                    }
                    return false;
                }
                if (op == D3D9_SHADER_OP_M3X2 &&
                    mask != D3D9_SHADER_WRITEMASK_XY) {
                    if (reason_out != NULL) {
                        *reason_out = "m3x2-writemask";
                    }
                    return false;
                }
                if ((op == D3D9_SHADER_OP_M4X4 || op == D3D9_SHADER_OP_M3X4) &&
                    mask != D3D9_SHADER_WRITEMASK_ALL) {
                    if (reason_out != NULL) {
                        *reason_out = "m4x4-m3x4-writemask";
                    }
                    return false;
                }
            } else if (reg_type != D3D9_SHADER_REG_ADDR) {
                uint32_t swiz = (tok & D3D9_SHADER_SWIZZLE_MASK) >>
                                D3D9_SHADER_SWIZZLE_SHIFT;

                if (reg_type == D3D9_SHADER_REG_INPUT &&
                    (reg_num >= D3D9_SHADER_MAX_VS_INPUTS ||
                     (dcl_mask & (1u << reg_num)) == 0u)) {
                    if (reason_out != NULL) {
                        *reason_out = "undeclared-input";
                    }
                    return false;
                }
                if (major == 1u && k == 1u &&
                    vmsvga3d_d3d9_shader_op_is_scalar_src(op) &&
                    !vmsvga3d_d3d9_shader_swizzle_is_replicate(swiz)) {
                    if (reason_out != NULL) {
                        *reason_out = "scalar-src-swizzle";
                    }
                    return false;
                }
                if (k == 1u && vmsvga3d_d3d9_shader_op_is_matrix(op) &&
                    reg_type == D3D9_SHADER_REG_TEMP) {
                    uint32_t dtok = code[pos + 1u];
                    if (vmsvga3d_d3d9_shader_reg_type(dtok) ==
                            D3D9_SHADER_REG_TEMP &&
                        (dtok & 0x7FFu) == reg_num) {
                        if (reason_out != NULL) {
                            *reason_out = "matrix-dst-src0-alias";
                        }
                        return false;
                    }
                }
            }
        }

        pos += 1u + param_count;
    }

    if (!saw_end || pos != dwords) {
        if (reason_out != NULL) {
            *reason_out = "missing-or-trailing-end";
        }
        return false;
    }
    return true;
}

/*
 * Independent strict D3D9 CreateVertexDeclaration validator:
 * enforces DWORD alignment ((Offset & 3) == 0), valid element sizes,
 * stream stride bounds, non-overlapping distinct offset groups, and D3DDECL_END.
 */
static bool validate_d3d9_vertex_layout(
    const VMSVGA3DD3D9VertexElement *elements, uint32_t decl_count,
    const VMSVGA3DD3D9VertexStream *streams, uint32_t stream_count,
    const char **reason_out)
{
    uint32_t s;

    if (reason_out != NULL) {
        *reason_out = "ok";
    }
    if (elements[decl_count].stream != VMSVGA3D_D3D9_DECL_END_STREAM ||
        elements[decl_count].type != 17u) {
        if (reason_out != NULL) {
            *reason_out = "missing-end";
        }
        return false;
    }

    for (s = 0; s < stream_count; s++) {
        uint32_t first = streams[s].first_decl;
        uint32_t count = streams[s].decl_count;
        uint32_t stride = streams[s].stride;
        uint32_t order[SVGA3D_MAX_VERTEX_ARRAYS];
        uint32_t i;
        uint32_t prev_off = 0;
        uint32_t prev_end = 0;

        if (count == 0u || count > SVGA3D_MAX_VERTEX_ARRAYS ||
            first + count > decl_count) {
            if (reason_out != NULL) {
                *reason_out = "bad-stream-range";
            }
            return false;
        }

        for (i = 0; i < count; i++) {
            uint32_t j = i;
            if (elements[first + i].stream != s) {
                if (reason_out != NULL) {
                    *reason_out = "stream-id-mismatch";
                }
                return false;
            }
            while (j > 0u &&
                   elements[first + order[j - 1u]].offset >
                       elements[first + i].offset) {
                order[j] = order[j - 1u];
                j--;
            }
            order[j] = i;
        }

        for (i = 0; i < count; i++) {
            const VMSVGA3DD3D9VertexElement *el = &elements[first + order[i]];
            uint32_t sz = vmsvga3d_d3d9_decl_type_size(el->type);

            if (sz == 0u) {
                if (reason_out != NULL) {
                    *reason_out = "unknown-type";
                }
                return false;
            }
            if ((el->offset & 3u) != 0u) {
                if (reason_out != NULL) {
                    *reason_out = "unaligned-offset";
                }
                return false;
            }
            if (stride != 0u && (uint32_t)el->offset + sz > stride) {
                if (reason_out != NULL) {
                    *reason_out = "exceeds-stride";
                }
                return false;
            }
            if (i > 0u) {
                if (el->offset == prev_off) {
                    if ((uint32_t)el->offset + sz > prev_end) {
                        prev_end = (uint32_t)el->offset + sz;
                    }
                } else {
                    if (el->offset < prev_end) {
                        if (reason_out != NULL) {
                            *reason_out = "overlapping-elements";
                        }
                        return false;
                    }
                    prev_off = el->offset;
                    prev_end = (uint32_t)el->offset + sz;
                }
            } else {
                prev_off = el->offset;
                prev_end = (uint32_t)el->offset + sz;
            }
        }
    }

    return true;
}

static SVGA3dVertexDecl make_decl(uint32_t sid, uint32_t stride,
                                  uint32_t offset, uint32_t type,
                                  uint32_t usage, uint32_t usage_index)
{
    SVGA3dVertexDecl d;
    memset(&d, 0, sizeof(d));
    d.identity.type = type;
    d.identity.method = SVGA3D_DECLMETHOD_DEFAULT;
    d.identity.usage = usage;
    d.identity.usageIndex = usage_index;
    d.array.surfaceId = sid;
    d.array.stride = stride;
    d.array.offset = offset;
    return d;
}

static void check_pes3_shader(const char *name, const uint32_t *raw,
                              uint32_t dwords, uint32_t expected_fixed_ops)
{
    uint32_t norm[512];
    uint32_t norm2[512];
    uint32_t norm_dwords = 0;
    uint32_t norm2_dwords = 0;
    const char *reason = NULL;
    bool changed;
    uint32_t diffs = 0;
    uint32_t i;

    CHECK(name, !validate_d3d9_vs_bytecode(raw, dwords, &reason),
          "raw PES 3 shader unexpectedly passed strict validation");
    CHECK(name, strcmp(reason, "m4x3-m3x3-writemask") == 0,
          "expected raw failure reason m4x3-m3x3-writemask, got %s", reason);

    changed = vmsvga3d_d3d9_normalize_legacy_shader_bytecode(
        VMSVGA3D_D3D9_SHADER_STAGE_VERTEX, raw, dwords, NULL, 0,
        norm, (uint32_t)(sizeof(norm) / sizeof(norm[0])), &norm_dwords);
    CHECK(name, changed, "normalizer returned false for failing PES 3 shader");
    CHECK(name, norm_dwords == dwords,
          "expected same dword count %u, got %u", dwords, norm_dwords);
    CHECK(name, validate_d3d9_vs_bytecode(norm, norm_dwords, &reason),
          "normalized PES 3 shader failed strict validation: %s", reason);

    for (i = 0; i < dwords; i++) {
        if (raw[i] != norm[i]) {
            diffs++;
            CHECK(name,
                  (raw[i] & ~D3D9_SHADER_WRITEMASK_MASK) ==
                      (norm[i] & ~D3D9_SHADER_WRITEMASK_MASK) &&
                      (raw[i] & D3D9_SHADER_WRITEMASK_MASK) ==
                          D3D9_SHADER_WRITEMASK_ALL &&
                      (norm[i] & D3D9_SHADER_WRITEMASK_MASK) ==
                          D3D9_SHADER_WRITEMASK_XYZ,
                  "unexpected token diff at [%u]: raw=0x%08x norm=0x%08x",
                  i, raw[i], norm[i]);
        }
    }
    CHECK(name, diffs == expected_fixed_ops,
          "expected %u matrix-op mask fixes, got %u", expected_fixed_ops, diffs);

    /* Idempotence: already-normalized bytecode must return false. */
    CHECK(name,
          !vmsvga3d_d3d9_normalize_legacy_shader_bytecode(
              VMSVGA3D_D3D9_SHADER_STAGE_VERTEX, norm, norm_dwords, NULL, 0,
              norm2, (uint32_t)(sizeof(norm2) / sizeof(norm2[0])),
              &norm2_dwords),
          "normalizer must be idempotent on normalized PES 3 shader");
}

static void test_pes3_captured_shaders_and_layouts(void)
{
    const char *T = "pes3_captured_shaders_and_layouts";

    check_pes3_shader("pes3_shid34", k_pes3_vs_shid34,
                      (uint32_t)(sizeof(k_pes3_vs_shid34) / sizeof(uint32_t)),
                      2u);
    check_pes3_shader("pes3_shid9", k_pes3_vs_shid9,
                      (uint32_t)(sizeof(k_pes3_vs_shid9) / sizeof(uint32_t)),
                      7u);
    check_pes3_shader("pes3_shid11", k_pes3_vs_shid11,
                      (uint32_t)(sizeof(k_pes3_vs_shid11) / sizeof(uint32_t)),
                      9u);
    check_pes3_shader("pes3_shid17_shadow", k_pes3_vs_shid17,
                      (uint32_t)(sizeof(k_pes3_vs_shid17) / sizeof(uint32_t)),
                      3u);
    check_pes3_shader("pes3_shid39_morph", k_pes3_vs_shid39,
                      (uint32_t)(sizeof(k_pes3_vs_shid39) / sizeof(uint32_t)),
                      7u);

    /* PES 3 shid=9/10/17: 3-bone skinned player / shadow (stride=48). */
    {
        SVGA3dVertexDecl decls[5] = {
            make_decl(100, 48, 0,  SVGA3D_DECLTYPE_FLOAT3, 0, 0),
            make_decl(100, 48, 12, SVGA3D_DECLTYPE_FLOAT3, 1, 0),
            make_decl(100, 48, 24, SVGA3D_DECLTYPE_UBYTE4, 2, 0),
            make_decl(100, 48, 25, SVGA3D_DECLTYPE_FLOAT3, 3, 0),
            make_decl(100, 48, 37, SVGA3D_DECLTYPE_FLOAT2, 4, 0),
        };
        VMSVGA3DD3D9VertexElement els[8];
        VMSVGA3DD3D9VertexStream streams[4];
        uint32_t stream_count = 0;
        const char *reason = NULL;

        CHECK(T, vmsvga3d_d3d9_vertex_layout(decls, 5, NULL, 0, els, 8,
                                             streams, 4, &stream_count),
              "shid=9 layout failed");
        CHECK(T, stream_count == 1u, "shid=9 stream_count=%u", stream_count);
        CHECK(T,
              els[0].offset == 0u && els[1].offset == 12u &&
                  els[2].offset == 24u && els[3].offset == 28u &&
                  els[4].offset == 40u,
              "shid=9 repaired offsets mismatch: %u,%u,%u,%u,%u",
              els[0].offset, els[1].offset, els[2].offset, els[3].offset,
              els[4].offset);
        CHECK(T, validate_d3d9_vertex_layout(els, 5, streams, stream_count,
                                             &reason),
              "shid=9 layout invalid: %s", reason);
    }

    /* PES 3 shid=11: 4-bone skinned player (stride=52). */
    {
        SVGA3dVertexDecl decls[5] = {
            make_decl(101, 52, 0,  SVGA3D_DECLTYPE_FLOAT3, 0, 0),
            make_decl(101, 52, 12, SVGA3D_DECLTYPE_FLOAT4, 1, 0),
            make_decl(101, 52, 28, SVGA3D_DECLTYPE_UBYTE4, 2, 0),
            make_decl(101, 52, 29, SVGA3D_DECLTYPE_FLOAT3, 3, 0),
            make_decl(101, 52, 41, SVGA3D_DECLTYPE_FLOAT2, 4, 0),
        };
        VMSVGA3DD3D9VertexElement els[8];
        VMSVGA3DD3D9VertexStream streams[4];
        uint32_t stream_count = 0;
        const char *reason = NULL;

        CHECK(T, vmsvga3d_d3d9_vertex_layout(decls, 5, NULL, 0, els, 8,
                                             streams, 4, &stream_count),
              "shid=11 layout failed");
        CHECK(T, stream_count == 1u, "shid=11 stream_count=%u", stream_count);
        CHECK(T,
              els[0].offset == 0u && els[1].offset == 12u &&
                  els[2].offset == 28u && els[3].offset == 32u &&
                  els[4].offset == 44u,
              "shid=11 repaired offsets mismatch: %u,%u,%u,%u,%u",
              els[0].offset, els[1].offset, els[2].offset, els[3].offset,
              els[4].offset);
        CHECK(T, validate_d3d9_vertex_layout(els, 5, streams, stream_count,
                                             &reason),
              "shid=11 layout invalid: %s", reason);
    }

    /* PES 3 shid=39: 3-stream facial/morph skinned player (48 + 12 + 12). */
    {
        SVGA3dVertexDecl decls[7] = {
            make_decl(102, 48, 0,  SVGA3D_DECLTYPE_FLOAT3, 0, 0),
            make_decl(102, 48, 12, SVGA3D_DECLTYPE_FLOAT3, 1, 0),
            make_decl(102, 48, 24, SVGA3D_DECLTYPE_UBYTE4, 2, 0),
            make_decl(102, 48, 25, SVGA3D_DECLTYPE_FLOAT3, 3, 0),
            make_decl(102, 48, 37, SVGA3D_DECLTYPE_FLOAT2, 4, 0),
            make_decl(103, 12, 0,  SVGA3D_DECLTYPE_FLOAT3, 10, 0),
            make_decl(104, 12, 0,  SVGA3D_DECLTYPE_FLOAT3, 10, 1),
        };
        VMSVGA3DD3D9VertexElement els[10];
        VMSVGA3DD3D9VertexStream streams[4];
        uint32_t stream_count = 0;
        const char *reason = NULL;

        CHECK(T, vmsvga3d_d3d9_vertex_layout(decls, 7, NULL, 0, els, 10,
                                             streams, 4, &stream_count),
              "shid=39 layout failed");
        CHECK(T, stream_count == 3u, "shid=39 stream_count=%u", stream_count);
        CHECK(T,
              els[0].offset == 0u && els[1].offset == 12u &&
                  els[2].offset == 24u && els[3].offset == 28u &&
                  els[4].offset == 40u && els[5].offset == 0u &&
                  els[6].offset == 0u,
              "shid=39 repaired offsets mismatch");
        CHECK(T, validate_d3d9_vertex_layout(els, 7, streams, stream_count,
                                             &reason),
              "shid=39 layout invalid: %s", reason);
    }
}

static void test_matrix_op_writemask_variants(void)
{
    const char *T = "matrix_op_writemask_variants";
    uint32_t norm[128];
    uint32_t norm_dwords = 0;
    const char *reason = NULL;

    /* Combined legacy D3D8 vs_1_1: missing dcl + a0.xyzw + m4x3.xyzw +
     * m3x3.0 + m3x2.xyzw + m3x2.xyz + m4x4.0 + m3x4.0 + rcp unswizzled +
     * oFog.x -> must normalize cleanly in one pass. */
    static const uint32_t combined_vs11[] = {
        0xfffe0101u,
        /* mov a0.xyzw, v0.xxxx */
        0x00000001u, 0xb00f0000u, 0x90000000u,
        /* m4x3 r0.xyzw, v0, c0[a0.x] */
        0x00000015u, 0x800f0000u, 0x90e40000u, 0xa0e42000u,
        /* m3x3 r1 (mask=0), v1, c4 */
        0x00000017u, 0x80000001u, 0x90e40001u, 0xa0e40004u,
        /* m3x2 r2.xyzw, v1, c8 */
        0x00000018u, 0x800f0002u, 0x90e40001u, 0xa0e40008u,
        /* m3x2 r3.xyz, v1, c10 */
        0x00000018u, 0x80070003u, 0x90e40001u, 0xa0e4000au,
        /* m4x4 oPos (mask=0), v0, c12 */
        0x00000014u, 0xc0000000u, 0x90e40000u, 0xa0e4000cu,
        /* m3x4 r4 (mask=0), v0, c16 */
        0x00000016u, 0x80000004u, 0x90e40000u, 0xa0e40010u,
        /* rcp r5.x, r4 (unswizzled 0xE4) */
        0x00000006u, 0x80010005u, 0x80e40004u,
        /* mov oFog.x, r5.xxxx */
        0x00000001u, 0xc0010001u, 0x80000005u,
        0x0000ffffu,
    };
    SVGA3dVertexDecl decls[2] = {
        make_decl(1, 24, 0, SVGA3D_DECLTYPE_FLOAT3, 0, 0),
        make_decl(1, 24, 12, SVGA3D_DECLTYPE_FLOAT3, 3, 0),
    };

    CHECK(T,
          vmsvga3d_d3d9_normalize_legacy_shader_bytecode(
              VMSVGA3D_D3D9_SHADER_STAGE_VERTEX, combined_vs11,
              (uint32_t)(sizeof(combined_vs11) / sizeof(uint32_t)),
              decls, 2, norm, 128, &norm_dwords),
          "combined legacy vs_1_1 was not normalized");
    CHECK(T, validate_d3d9_vs_bytecode(norm, norm_dwords, &reason),
          "normalized combined vs_1_1 invalid: %s", reason);

    /* vs_2_0 with m4x3.xyzw and m3x2.xyzw (inst length encoded in bits 24..27). */
    {
        static const uint32_t vs20[] = {
            0xfffe0200u,
            0x0200001fu, 0x80000000u, 0x900f0000u,
            0x03000015u, 0x800f0000u, 0x90e40000u, 0xa0e40000u,
            0x03000018u, 0x800f0001u, 0x90e40000u, 0xa0e40004u,
            0x03000014u, 0xc00f0000u, 0x90e40000u, 0xa0e40008u,
            0x0000ffffu,
        };
        CHECK(T,
              vmsvga3d_d3d9_normalize_legacy_shader_bytecode(
                  VMSVGA3D_D3D9_SHADER_STAGE_VERTEX, vs20,
                  (uint32_t)(sizeof(vs20) / sizeof(uint32_t)),
                  NULL, 0, norm, 128, &norm_dwords),
              "vs_2_0 matrix op masks were not normalized");
        CHECK(T, validate_d3d9_vs_bytecode(norm, norm_dwords, &reason),
              "normalized vs_2_0 invalid: %s", reason);
    }

    /* Already-valid vs_1_1 shader must return false (untouched). */
    {
        static const uint32_t valid_vs11[] = {
            0xfffe0101u,
            0x0000001fu, 0x80000000u, 0x900f0000u,
            0x00000015u, 0x80070000u, 0x90e40000u, 0xa0e40000u,
            0x00000018u, 0x80030001u, 0x90e40000u, 0xa0e40004u,
            0x00000014u, 0xc00f0000u, 0x90e40000u, 0xa0e40008u,
            0x0000ffffu,
        };
        CHECK(T, validate_d3d9_vs_bytecode(valid_vs11,
                                           (uint32_t)(sizeof(valid_vs11) /
                                                      sizeof(uint32_t)),
                                           &reason),
              "valid_vs11 unexpectedly failed validator: %s", reason);
        CHECK(T,
              !vmsvga3d_d3d9_normalize_legacy_shader_bytecode(
                  VMSVGA3D_D3D9_SHADER_STAGE_VERTEX, valid_vs11,
                  (uint32_t)(sizeof(valid_vs11) / sizeof(uint32_t)),
                  NULL, 0, norm, 128, &norm_dwords),
              "already-valid vs_1_1 should not be rewritten");
    }

    /* vs_3_0 must not be rewritten by legacy normalizer. */
    {
        static const uint32_t vs30[] = {
            0xfffe0300u,
            0x0200001fu, 0x80000000u, 0x900f0000u,
            0x03000015u, 0x800f0000u, 0x90e40000u, 0xa0e40000u,
            0x0000ffffu,
        };
        CHECK(T,
              !vmsvga3d_d3d9_normalize_legacy_shader_bytecode(
                  VMSVGA3D_D3D9_SHADER_STAGE_VERTEX, vs30,
                  (uint32_t)(sizeof(vs30) / sizeof(uint32_t)),
                  NULL, 0, norm, 128, &norm_dwords),
              "vs_3_0 must not be modified by legacy normalizer");
    }
}

static void test_ubyte4_offset_edge_cases_and_safety(void)
{
    const char *T = "ubyte4_offset_edge_cases_and_safety";
    VMSVGA3DD3D9VertexElement els[16];
    VMSVGA3DD3D9VertexStream streams[4];
    uint32_t stream_count = 0;
    const char *reason = NULL;

    /* 1. UBYTE4 at offset 0. */
    {
        SVGA3dVertexDecl decls[2] = {
            make_decl(1, 16, 0, SVGA3D_DECLTYPE_UBYTE4, 2, 0),
            make_decl(1, 16, 1, SVGA3D_DECLTYPE_FLOAT3, 0, 0),
        };
        CHECK(T, vmsvga3d_d3d9_vertex_layout(decls, 2, NULL, 0, els, 16,
                                             streams, 4, &stream_count),
              "ubyte4 at 0 failed");
        CHECK(T, els[0].offset == 0u && els[1].offset == 4u,
              "ubyte4 at 0 got %u,%u", els[0].offset, els[1].offset);
        CHECK(T, validate_d3d9_vertex_layout(els, 2, streams, stream_count,
                                             &reason),
              "ubyte4 at 0 invalid: %s", reason);
    }

    /* 2. Two UBYTE4 elements in one stream (cumulative +6 shift). */
    {
        SVGA3dVertexDecl decls[5] = {
            make_decl(2, 40, 0,  SVGA3D_DECLTYPE_FLOAT3, 0, 0),
            make_decl(2, 40, 12, SVGA3D_DECLTYPE_UBYTE4, 2, 0),
            make_decl(2, 40, 13, SVGA3D_DECLTYPE_FLOAT2, 5, 0),
            make_decl(2, 40, 21, SVGA3D_DECLTYPE_UBYTE4, 2, 1),
            make_decl(2, 40, 22, SVGA3D_DECLTYPE_FLOAT3, 3, 0),
        };
        CHECK(T, vmsvga3d_d3d9_vertex_layout(decls, 5, NULL, 0, els, 16,
                                             streams, 4, &stream_count),
              "two ubyte4 failed");
        CHECK(T,
              els[0].offset == 0u && els[1].offset == 12u &&
                  els[2].offset == 16u && els[3].offset == 24u &&
                  els[4].offset == 28u,
              "two ubyte4 got %u,%u,%u,%u,%u",
              els[0].offset, els[1].offset, els[2].offset, els[3].offset,
              els[4].offset);
        CHECK(T, validate_d3d9_vertex_layout(els, 5, streams, stream_count,
                                             &reason),
              "two ubyte4 invalid: %s", reason);
    }

    /* 3. UBYTE4 followed by D3DVSD_SKIP(1) (4-byte skip -> raw delta = 5). */
    {
        SVGA3dVertexDecl decls[3] = {
            make_decl(3, 32, 0,  SVGA3D_DECLTYPE_FLOAT3, 0, 0),
            make_decl(3, 32, 12, SVGA3D_DECLTYPE_UBYTE4, 2, 0),
            make_decl(3, 32, 17, SVGA3D_DECLTYPE_FLOAT3, 3, 0),
        };
        CHECK(T, vmsvga3d_d3d9_vertex_layout(decls, 3, NULL, 0, els, 16,
                                             streams, 4, &stream_count),
              "ubyte4+skip failed");
        CHECK(T, els[0].offset == 0u && els[1].offset == 12u &&
                     els[2].offset == 20u,
              "ubyte4+skip got %u,%u,%u", els[0].offset, els[1].offset,
              els[2].offset);
        CHECK(T, validate_d3d9_vertex_layout(els, 3, streams, stream_count,
                                             &reason),
              "ubyte4+skip invalid: %s", reason);
    }

    /* 4. Out-of-order decls + non-zero base offset. */
    {
        SVGA3dVertexDecl decls[5] = {
            make_decl(4, 48, 1037, SVGA3D_DECLTYPE_FLOAT2, 4, 0),
            make_decl(4, 48, 1000, SVGA3D_DECLTYPE_FLOAT3, 0, 0),
            make_decl(4, 48, 1025, SVGA3D_DECLTYPE_FLOAT3, 3, 0),
            make_decl(4, 48, 1024, SVGA3D_DECLTYPE_UBYTE4, 2, 0),
            make_decl(4, 48, 1012, SVGA3D_DECLTYPE_FLOAT3, 1, 0),
        };
        CHECK(T, vmsvga3d_d3d9_vertex_layout(decls, 5, NULL, 0, els, 16,
                                             streams, 4, &stream_count),
              "shuffled+base failed");
        CHECK(T, streams[0].source_offset == 1000u,
              "expected source_offset 1000, got %u", streams[0].source_offset);
        CHECK(T,
              els[0].offset == 40u && els[1].offset == 0u &&
                  els[2].offset == 28u && els[3].offset == 24u &&
                  els[4].offset == 12u,
              "shuffled+base got %u,%u,%u,%u,%u",
              els[0].offset, els[1].offset, els[2].offset, els[3].offset,
              els[4].offset);
        CHECK(T, validate_d3d9_vertex_layout(els, 5, streams, stream_count,
                                             &reason),
              "shuffled+base invalid: %s", reason);
    }

    /* 5. Same-offset aliasing with UBYTE4 + D3DCOLOR. */
    {
        SVGA3dVertexDecl decls[4] = {
            make_decl(5, 24, 0,  SVGA3D_DECLTYPE_FLOAT3,   0, 0),
            make_decl(5, 24, 12, SVGA3D_DECLTYPE_UBYTE4,   2, 0),
            make_decl(5, 24, 12, SVGA3D_DECLTYPE_D3DCOLOR, 10, 0),
            make_decl(5, 24, 13, SVGA3D_DECLTYPE_FLOAT2,   5, 0),
        };
        CHECK(T, vmsvga3d_d3d9_vertex_layout(decls, 4, NULL, 0, els, 16,
                                             streams, 4, &stream_count),
              "aliased ubyte4 failed");
        CHECK(T,
              els[0].offset == 0u && els[1].offset == 12u &&
                  els[2].offset == 12u && els[3].offset == 16u,
              "aliased ubyte4 got %u,%u,%u,%u",
              els[0].offset, els[1].offset, els[2].offset, els[3].offset);
        CHECK(T, validate_d3d9_vertex_layout(els, 4, streams, stream_count,
                                             &reason),
              "aliased ubyte4 invalid: %s", reason);
    }

    /* 6. Already-aligned UBYTE4 stream -> untouched. */
    {
        SVGA3dVertexDecl decls[3] = {
            make_decl(6, 28, 0,  SVGA3D_DECLTYPE_FLOAT3, 0, 0),
            make_decl(6, 28, 12, SVGA3D_DECLTYPE_UBYTE4, 2, 0),
            make_decl(6, 28, 16, SVGA3D_DECLTYPE_FLOAT3, 3, 0),
        };
        CHECK(T, vmsvga3d_d3d9_vertex_layout(decls, 3, NULL, 0, els, 16,
                                             streams, 4, &stream_count),
              "aligned ubyte4 failed");
        CHECK(T, els[0].offset == 0u && els[1].offset == 12u &&
                     els[2].offset == 16u,
              "aligned ubyte4 modified: %u,%u,%u",
              els[0].offset, els[1].offset, els[2].offset);
    }

    /* 7. Negative safety: unaligned stream WITHOUT UBYTE4 -> untouched. */
    {
        SVGA3dVertexDecl decls[3] = {
            make_decl(7, 32, 0,  SVGA3D_DECLTYPE_FLOAT3,   0, 0),
            make_decl(7, 32, 12, SVGA3D_DECLTYPE_D3DCOLOR, 10, 0),
            make_decl(7, 32, 13, SVGA3D_DECLTYPE_FLOAT3,   3, 0),
        };
        CHECK(T, vmsvga3d_d3d9_vertex_layout(decls, 3, NULL, 0, els, 16,
                                             streams, 4, &stream_count),
              "non-ubyte4 layout failed");
        CHECK(T, els[0].offset == 0u && els[1].offset == 12u &&
                     els[2].offset == 13u,
              "non-ubyte4 stream must stay untouched, got %u,%u,%u",
              els[0].offset, els[1].offset, els[2].offset);
    }

    /* 8. Negative safety: repair would overflow stride -> untouched. */
    {
        SVGA3dVertexDecl decls[5] = {
            make_decl(8, 45, 0,  SVGA3D_DECLTYPE_FLOAT3, 0, 0),
            make_decl(8, 45, 12, SVGA3D_DECLTYPE_FLOAT3, 1, 0),
            make_decl(8, 45, 24, SVGA3D_DECLTYPE_UBYTE4, 2, 0),
            make_decl(8, 45, 25, SVGA3D_DECLTYPE_FLOAT3, 3, 0),
            make_decl(8, 45, 37, SVGA3D_DECLTYPE_FLOAT2, 4, 0),
        };
        CHECK(T, vmsvga3d_d3d9_vertex_layout(decls, 5, NULL, 0, els, 16,
                                             streams, 4, &stream_count),
              "stride-overflow layout failed");
        CHECK(T, els[3].offset == 25u && els[4].offset == 37u,
              "stride-overflow stream must stay untouched, got %u,%u",
              els[3].offset, els[4].offset);
    }

    /* 9. Negative safety: UBYTE4 with delta == 2 (not 1 mod 4) -> untouched. */
    {
        SVGA3dVertexDecl decls[2] = {
            make_decl(9, 20, 0, SVGA3D_DECLTYPE_UBYTE4, 2, 0),
            make_decl(9, 20, 2, SVGA3D_DECLTYPE_FLOAT3, 3, 0),
        };
        CHECK(T, vmsvga3d_d3d9_vertex_layout(decls, 2, NULL, 0, els, 16,
                                             streams, 4, &stream_count),
              "delta-2 layout failed");
        CHECK(T, els[1].offset == 2u,
              "delta-2 stream must stay untouched, got %u", els[1].offset);
    }
}

static void test_randomized_vgpu9_stress(void)
{
    const char *T = "randomized_vgpu9_stress";
    uint64_t rng = g_seed ^ 0x9E3779B97F4A7C15ULL;
    static const uint8_t k_types[] = {
        SVGA3D_DECLTYPE_FLOAT1,
        SVGA3D_DECLTYPE_FLOAT2,
        SVGA3D_DECLTYPE_FLOAT3,
        SVGA3D_DECLTYPE_FLOAT4,
        SVGA3D_DECLTYPE_D3DCOLOR,
        SVGA3D_DECLTYPE_UBYTE4,
        SVGA3D_DECLTYPE_SHORT2,
        SVGA3D_DECLTYPE_SHORT4,
    };
    uint32_t iter;

    /* A. Randomized UBYTE4 vertex-layout round-trip recovery. */
    for (iter = 0; iter < 512u; iter++) {
        uint32_t n = 2u + (uint32_t)(xorshift64(&rng) % 7u);
        uint32_t base_off = (uint32_t)(xorshift64(&rng) % 64u) * 4u;
        bool inject_bug = (xorshift64(&rng) & 1u) != 0u;
        SVGA3dVertexDecl decls[8];
        uint32_t true_rel[8];
        uint32_t perm[8];
        SVGA3dVertexDecl shuffled[8];
        uint32_t true_off = 0;
        uint32_t bug_off = 0;
        uint32_t ubyte4_pos = (uint32_t)(xorshift64(&rng) % (n - 1u));
        uint32_t i;
        uint32_t stride;
        VMSVGA3DD3D9VertexElement els[10];
        VMSVGA3DD3D9VertexStream streams[4];
        uint32_t stream_count = 0;
        const char *reason = NULL;

        for (i = 0; i < n; i++) {
            uint8_t t = (i == ubyte4_pos)
                            ? SVGA3D_DECLTYPE_UBYTE4
                            : k_types[xorshift64(&rng) %
                                      (sizeof(k_types) / sizeof(k_types[0]))];
            uint32_t sz = vmsvga3d_d3d9_decl_type_size(t);
            uint32_t skip = (i > 0u && (xorshift64(&rng) % 4u) == 0u) ? 4u : 0u;

            true_off += skip;
            bug_off += skip;
            true_rel[i] = true_off;
            decls[i] = make_decl(500u + (iter & 31u), 0,
                                 base_off + (inject_bug ? bug_off : true_off),
                                 t, i, 0);
            true_off += sz;
            bug_off += (t == SVGA3D_DECLTYPE_UBYTE4) ? 1u : sz;
            perm[i] = i;
        }
        stride = true_off + (uint32_t)(xorshift64(&rng) % 3u) * 4u;
        for (i = 0; i < n; i++) {
            decls[i].array.stride = stride;
        }

        /* Fisher-Yates shuffle to stress out-of-order decl arrays. */
        for (i = n - 1u; i > 0u; i--) {
            uint32_t j = (uint32_t)(xorshift64(&rng) % (i + 1u));
            uint32_t tmp = perm[i];
            perm[i] = perm[j];
            perm[j] = tmp;
        }
        for (i = 0; i < n; i++) {
            shuffled[i] = decls[perm[i]];
        }

        CHECK(T, vmsvga3d_d3d9_vertex_layout(shuffled, n, NULL, 0, els, 10,
                                             streams, 4, &stream_count),
              "rand layout iter=%u failed", iter);
        CHECK(T, stream_count == 1u && streams[0].source_offset == base_off,
              "rand layout iter=%u stream=%u base=%u (exp %u)",
              iter, stream_count, streams[0].source_offset, base_off);
        for (i = 0; i < n; i++) {
            CHECK(T, els[i].offset == true_rel[perm[i]],
                  "rand layout iter=%u elem=%u got off=%u exp=%u (bug=%u)",
                  iter, i, els[i].offset, true_rel[perm[i]],
                  (uint32_t)inject_bug);
        }
        CHECK(T, validate_d3d9_vertex_layout(els, n, streams, stream_count,
                                             &reason),
              "rand layout iter=%u invalid: %s", iter, reason);
    }

    /* B. Randomized legacy vs_1_1 / vs_2_0 matrix-op shader normalization. */
    for (iter = 0; iter < 512u; iter++) {
        uint32_t src[128];
        uint32_t dst[192];
        uint32_t dst2[192];
        uint32_t len = 0;
        uint32_t dst_len = 0;
        uint32_t dst2_len = 0;
        bool sm2 = (xorshift64(&rng) & 1u) != 0u;
        bool include_dcl = sm2 || ((xorshift64(&rng) & 1u) != 0u);
        uint32_t op_count = 1u + (uint32_t)(xorshift64(&rng) % 10u);
        bool expect_change = !include_dcl;
        SVGA3dVertexDecl decls[2] = {
            make_decl(1, 24, 0, SVGA3D_DECLTYPE_FLOAT3, 0, 0),
            make_decl(1, 24, 12, SVGA3D_DECLTYPE_FLOAT3, 3, 0),
        };
        uint32_t k;
        const char *reason = NULL;
        bool changed;

        src[len++] = sm2 ? 0xfffe0200u : 0xfffe0101u;
        if (include_dcl) {
            uint32_t dcl_op = sm2 ? 0x0200001fu : 0x0000001fu;
            src[len++] = dcl_op;
            src[len++] = 0x80000000u;
            src[len++] = 0x900f0000u;
            src[len++] = dcl_op;
            src[len++] = 0x80000003u;
            src[len++] = 0x900f0001u;
        }

        for (k = 0; k < op_count; k++) {
            uint32_t kind = (uint32_t)(xorshift64(&rng) % 6u);
            uint32_t reg = (uint32_t)(xorshift64(&rng) % 8u);
            uint32_t in_reg = (uint32_t)(xorshift64(&rng) & 1u);
            uint32_t c_reg = (uint32_t)(xorshift64(&rng) % 32u);
            uint32_t sz_bits = sm2 ? (3u << 24) : 0u;
            uint32_t op;
            uint32_t mask;

            if (kind == 0u || kind == 1u) {
                op = (kind == 0u) ? D3D9_SHADER_OP_M4X3 : D3D9_SHADER_OP_M3X3;
                mask = ((xorshift64(&rng) & 1u) != 0u)
                           ? D3D9_SHADER_WRITEMASK_ALL
                           : D3D9_SHADER_WRITEMASK_XYZ;
                if (mask != D3D9_SHADER_WRITEMASK_XYZ) {
                    expect_change = true;
                }
            } else if (kind == 2u) {
                uint32_t pick = (uint32_t)(xorshift64(&rng) % 4u);
                op = D3D9_SHADER_OP_M3X2;
                mask = (pick == 0u) ? 0u
                       : (pick == 1u) ? D3D9_SHADER_WRITEMASK_ALL
                       : (pick == 2u) ? D3D9_SHADER_WRITEMASK_XYZ
                                      : D3D9_SHADER_WRITEMASK_XY;
                if (mask != D3D9_SHADER_WRITEMASK_XY) {
                    expect_change = true;
                }
            } else if (kind == 3u || kind == 4u) {
                op = (kind == 3u) ? D3D9_SHADER_OP_M4X4 : D3D9_SHADER_OP_M3X4;
                mask = ((xorshift64(&rng) & 1u) != 0u)
                           ? 0u
                           : D3D9_SHADER_WRITEMASK_ALL;
                if (mask != D3D9_SHADER_WRITEMASK_ALL) {
                    expect_change = true;
                }
            } else {
                /* oFog write with .x or .xyzw */
                uint32_t mov_sz = sm2 ? (2u << 24) : 0u;
                mask = ((xorshift64(&rng) & 1u) != 0u)
                           ? D3D9_SHADER_WRITEMASK_X
                           : D3D9_SHADER_WRITEMASK_ALL;
                if (mask != D3D9_SHADER_WRITEMASK_ALL) {
                    expect_change = true;
                }
                src[len++] = mov_sz | D3D9_SHADER_OP_MOV;
                src[len++] = 0xc0000001u | mask;
                src[len++] = 0x90000000u | in_reg;
                continue;
            }

            src[len++] = sz_bits | op;
            src[len++] = 0x80000000u | mask | reg;
            src[len++] = 0x90e40000u | in_reg;
            src[len++] = 0xa0e40000u | c_reg;
        }
        src[len++] = D3D9_SHADER_OP_END;

        changed = vmsvga3d_d3d9_normalize_legacy_shader_bytecode(
            VMSVGA3D_D3D9_SHADER_STAGE_VERTEX, src, len, decls, 2,
            dst, 192, &dst_len);
        CHECK(T, changed == expect_change,
              "rand shader iter=%u sm2=%u changed=%u exp=%u",
              iter, (uint32_t)sm2, (uint32_t)changed, (uint32_t)expect_change);

        if (changed) {
            CHECK(T, validate_d3d9_vs_bytecode(dst, dst_len, &reason),
                  "rand shader iter=%u normalized invalid: %s", iter, reason);
            CHECK(T,
                  !vmsvga3d_d3d9_normalize_legacy_shader_bytecode(
                      VMSVGA3D_D3D9_SHADER_STAGE_VERTEX, dst, dst_len, decls, 2,
                      dst2, 192, &dst2_len),
                  "rand shader iter=%u normalizer not idempotent", iter);
        } else {
            CHECK(T, validate_d3d9_vs_bytecode(src, len, &reason),
                  "rand shader iter=%u unchanged shader invalid: %s",
                  iter, reason);
        }
    }
}

static void test_diag_texture_mip0_stats(void)
{
    const char *T = "diag_texture_mip0_stats";
    VMSVGA3DD3D9TextureMip0Stats stats;

    /* A8R8G8B8 with all-zero alpha vs opaque RGB: must expose nz_alpha=0. */
    {
        uint32_t px[16];
        uint32_t i;
        for (i = 0u; i < 16u; i++) {
            px[i] = 0x00112233u + i;
        }
        CHECK(T,
              vmsvga3d_d3d9_inspect_texture_mip0(SVGA3D_A8R8G8B8, 4u, 4u, 16u,
                                                 (const uint8_t *)px,
                                                 sizeof(px), &stats),
              "A8R8G8B8 zero-alpha inspect failed");
        CHECK(T, stats.sampled_pixels == 16u && stats.nonzero_rgb_pixels == 16u,
              "A8R8G8B8 zero-alpha rgb count mismatch");
        CHECK(T,
              stats.nonzero_alpha_pixels == 0u && stats.min_alpha == 0u &&
                  stats.max_alpha == 0u && stats.sample_first == 0x00112233u &&
                  stats.sample_last == 0x00112242u,
              "A8R8G8B8 zero-alpha stats mismatch");
    }

    /* A8R8G8B8 mixed alpha with padded pitch. */
    {
        uint8_t buf[4 * 24];
        uint32_t y;
        memset(buf, 0, sizeof(buf));
        for (y = 0u; y < 4u; y++) {
            uint32_t row_px[4] = {
                0x00000000u,
                0x80203040u,
                0xFF556677u,
                0xFF000000u,
            };
            memcpy(buf + (size_t)y * 24u, row_px, sizeof(row_px));
        }
        CHECK(T,
              vmsvga3d_d3d9_inspect_texture_mip0(SVGA3D_A8R8G8B8, 4u, 4u, 24u,
                                                 buf, sizeof(buf), &stats),
              "A8R8G8B8 padded inspect failed");
        CHECK(T,
              stats.sampled_pixels == 16u && stats.nonzero_rgb_pixels == 8u &&
                  stats.nonzero_alpha_pixels == 12u &&
                  stats.full_alpha_pixels == 8u && stats.min_alpha == 0u &&
                  stats.max_alpha == 255u && stats.sample_mid == 0xFF556677u,
              "A8R8G8B8 padded stats mismatch");
    }

    /* X8R8G8B8 treats alpha as implicit 255 even when top byte is 0. */
    {
        uint32_t px[4] = { 0x00010203u, 0x00000000u, 0x00ABCDEFu, 0x00102030u };
        CHECK(T,
              vmsvga3d_d3d9_inspect_texture_mip0(SVGA3D_X8R8G8B8, 2u, 2u, 8u,
                                                 (const uint8_t *)px,
                                                 sizeof(px), &stats),
              "X8R8G8B8 inspect failed");
        CHECK(T,
              stats.nonzero_rgb_pixels == 3u &&
                  stats.nonzero_alpha_pixels == 4u &&
                  stats.full_alpha_pixels == 4u && stats.min_alpha == 255u,
              "X8R8G8B8 alpha mismatch");
    }

    /* 16-bit A1R5G5B5 and A4R4G4B4 formats. */
    {
        uint16_t px1555[4] = { 0x001Fu, 0x801Fu, 0x0000u, 0x8000u };
        uint16_t px4444[4] = { 0x0123u, 0xF123u, 0x8000u, 0x0000u };
        CHECK(T,
              vmsvga3d_d3d9_inspect_texture_mip0(SVGA3D_A1R5G5B5, 2u, 2u, 4u,
                                                 (const uint8_t *)px1555,
                                                 sizeof(px1555), &stats),
              "A1R5G5B5 inspect failed");
        CHECK(T,
              stats.nonzero_rgb_pixels == 2u &&
                  stats.nonzero_alpha_pixels == 2u && stats.min_alpha == 0u &&
                  stats.max_alpha == 255u,
              "A1R5G5B5 stats mismatch");
        CHECK(T,
              vmsvga3d_d3d9_inspect_texture_mip0(SVGA3D_A4R4G4B4, 2u, 2u, 4u,
                                                 (const uint8_t *)px4444,
                                                 sizeof(px4444), &stats),
              "A4R4G4B4 inspect failed");
        CHECK(T,
              stats.nonzero_rgb_pixels == 2u &&
                  stats.nonzero_alpha_pixels == 2u &&
                  stats.full_alpha_pixels == 1u && stats.min_alpha == 0u &&
                  stats.max_alpha == 255u,
              "A4R4G4B4 stats mismatch");
    }

    /* Truncated/unsupported/invalid inputs fail safely without OOB reads. */
    {
        uint8_t tiny[4] = { 0 };
        CHECK(T,
              !vmsvga3d_d3d9_inspect_texture_mip0(SVGA3D_A8R8G8B8, 4u, 4u, 16u,
                                                  tiny, sizeof(tiny), &stats),
              "truncated A8R8G8B8 should fail");
        CHECK(T,
              !vmsvga3d_d3d9_inspect_texture_mip0(SVGA3D_DXT1, 4u, 4u, 8u,
                                                  tiny, sizeof(tiny), &stats),
              "unsupported DXT1 should fail");
        CHECK(T,
              !vmsvga3d_d3d9_inspect_texture_mip0(SVGA3D_A8R8G8B8, 0u, 4u, 16u,
                                                  tiny, sizeof(tiny), &stats),
              "zero width should fail");
    }
}

static void test_diag_vertex_sampling(void)
{
    const char *T = "diag_vertex_sampling";

    /* PES 3 3-bone stride=48 indexed draw with indices well above 0 (ignores
     * rangeHint mismatch and decodes exact UBYTE4 bone indices + floats). */
    {
        SVGA3dVertexDecl decls[5] = {
            make_decl(19u, 48u, 0u, SVGA3D_DECLTYPE_FLOAT3,
                      SVGA3D_DECLUSAGE_POSITION, 0u),
            make_decl(19u, 48u, 12u, SVGA3D_DECLTYPE_FLOAT3,
                      SVGA3D_DECLUSAGE_BLENDWEIGHT, 0u),
            make_decl(19u, 48u, 24u, SVGA3D_DECLTYPE_UBYTE4,
                      SVGA3D_DECLUSAGE_BLENDINDICES, 0u),
            make_decl(19u, 48u, 25u, SVGA3D_DECLTYPE_FLOAT3,
                      SVGA3D_DECLUSAGE_NORMAL, 0u),
            make_decl(19u, 48u, 37u, SVGA3D_DECLTYPE_FLOAT2,
                      SVGA3D_DECLUSAGE_PSIZE, 0u),
        };
        VMSVGA3DD3D9VertexElement elements[6];
        VMSVGA3DD3D9VertexStream streams[5];
        uint32_t stream_count = 0u;
        uint8_t vb[16 * 48];
        uint16_t ib[6] = { 12u, 10u, 15u, 11u, 13u, 14u };
        const uint8_t *sdata[1] = { vb };
        size_t ssizes[1] = { sizeof(vb) };
        VMSVGA3DD3D9VertexSample sample;
        float pos[3] = { 12.5f, 340.25f, -18.75f };
        float wt[3] = { 0.6f, 0.3f, 0.1f };
        uint8_t bones[4] = { 3u, 9u, 15u, 0u };
        float nrm[3] = { 0.0f, 1.0f, 0.0f };
        float uv[2] = { 0.25f, 0.75f };

        memset(vb, 0, sizeof(vb));
        memcpy(vb + 12u * 48u + 0u, pos, sizeof(pos));
        memcpy(vb + 12u * 48u + 12u, wt, sizeof(wt));
        memcpy(vb + 12u * 48u + 24u, bones, sizeof(bones));
        memcpy(vb + 12u * 48u + 28u, nrm, sizeof(nrm));
        memcpy(vb + 12u * 48u + 40u, uv, sizeof(uv));

        CHECK(T,
              vmsvga3d_d3d9_vertex_layout(decls, 5u, NULL, 0u, elements, 6u,
                                          streams, 5u, &stream_count) &&
                  stream_count == 1u,
              "layout failed (stream_count=%u)", stream_count);
        CHECK(T,
              vmsvga3d_d3d9_sample_draw_vertex(
                  elements, 5u, streams, stream_count, sdata, ssizes, true,
                  (const uint8_t *)ib, sizeof(ib), sizeof(uint16_t), 0u, 6u,
                  0, 0u, &sample),
              "indexed sample failed");
        CHECK(T,
              sample.valid && sample.indexed && sample.index_bounds_valid &&
                  sample.raw_index == 12u && sample.vertex_index == 12 &&
                  sample.scanned_min_idx == 10u &&
                  sample.scanned_max_idx == 15u && sample.elem_count == 5u,
              "indexed sample header mismatch");
        CHECK(T,
              sample.elem_ok[0] && sample.elem_f[0][0] == 12.5f &&
                  sample.elem_f[0][1] == 340.25f &&
                  sample.elem_f[0][2] == -18.75f,
              "sample position mismatch");
        CHECK(T,
              sample.elem_ok[2] && (sample.elem_u32[2] & 0xFFu) == 3u &&
                  ((sample.elem_u32[2] >> 8) & 0xFFu) == 9u &&
                  ((sample.elem_u32[2] >> 16) & 0xFFu) == 15u,
              "sample UBYTE4 mismatch");
        CHECK(T,
              sample.elem_ok[4] && sample.elem_f[4][0] == 0.25f &&
                  sample.elem_f[4][1] == 0.75f,
              "sample UV mismatch");

        /* Negative base_vertex_index producing vidx < 0 stays safe (elem_ok=0). */
        CHECK(T,
              vmsvga3d_d3d9_sample_draw_vertex(
                  elements, 5u, streams, stream_count, sdata, ssizes, true,
                  (const uint8_t *)ib, sizeof(ib), sizeof(uint16_t), 0u, 6u,
                  -20, 0u, &sample),
              "negative base_vertex_index should return valid header");
        CHECK(T, sample.vertex_index == -8 && !sample.elem_ok[0],
              "negative vidx must mark elem_ok false");

        /* OOB start_index fails cleanly without reading past index buffer. */
        CHECK(T,
              !vmsvga3d_d3d9_sample_draw_vertex(
                  elements, 5u, streams, stream_count, sdata, ssizes, true,
                  (const uint8_t *)ib, sizeof(ib), sizeof(uint16_t), 100u, 6u,
                  0, 0u, &sample),
              "OOB start_index should fail");
    }

    /* Randomized bounds/fuzz stress for both diagnostic helpers. */
    {
        uint64_t rng = g_seed ^ 0x51A75D1A9ULL;
        uint8_t buf[256];
        uint32_t iter;

        for (iter = 0u; iter < sizeof(buf); iter++) {
            buf[iter] = (uint8_t)(xorshift64(&rng) & 0xFFu);
        }
        for (iter = 0u; iter < 500u; iter++) {
            SVGA3dSurfaceFormat fmts[] = {
                SVGA3D_A8R8G8B8, SVGA3D_X8R8G8B8, SVGA3D_A1R5G5B5,
                SVGA3D_A4R4G4B4, SVGA3D_R5G6B5,   SVGA3D_LUMINANCE8_ALPHA8,
                SVGA3D_LUMINANCE8, SVGA3D_P8,     SVGA3D_DXT1,
            };
            VMSVGA3DD3D9TextureMip0Stats st;
            SVGA3dSurfaceFormat fmt =
                fmts[(uint32_t)(xorshift64(&rng) %
                                (sizeof(fmts) / sizeof(fmts[0])))];
            uint32_t w = (uint32_t)(xorshift64(&rng) % 17u);
            uint32_t h = (uint32_t)(xorshift64(&rng) % 17u);
            uint32_t pitch = (uint32_t)(xorshift64(&rng) % 128u);
            size_t dsz = (size_t)(xorshift64(&rng) % (sizeof(buf) + 1u));
            bool ok = vmsvga3d_d3d9_inspect_texture_mip0(fmt, w, h, pitch, buf,
                                                         dsz, &st);
            if (ok) {
                CHECK(T,
                      st.sampled_pixels > 0u &&
                          st.nonzero_rgb_pixels <= st.sampled_pixels &&
                          st.nonzero_alpha_pixels <= st.sampled_pixels &&
                          st.full_alpha_pixels <= st.nonzero_alpha_pixels &&
                          st.min_alpha <= st.max_alpha,
                      "rand tex stats invariant failed iter=%u", iter);
            }
        }
    }
}


static void test_matrix_op_dst_src0_alias(void)
{
    const char *T = "matrix_op_dst_src0_alias";
    const char *reason = NULL;
    uint32_t out[512];
    uint32_t out_len = 0u;

    /* 1. Verbatim NFSHP2 car-body shader shid=108: raw fails, normalized passes. */
    {
        bool ok;
        uint32_t i;
        bool saw_mov_r2 = false;
        bool saw_m3x3_r3_r2 = false;

        CHECK(T,
              !validate_d3d9_vs_bytecode(k_nfshp2_vs_shid108, 189u, &reason),
              "NFSHP2 shid=108 raw bytecode should fail strict D3D9 validation");

        memset(out, 0, sizeof(out));
        ok = vmsvga3d_d3d9_normalize_legacy_shader_bytecode(
            VMSVGA3D_D3D9_SHADER_STAGE_VERTEX, k_nfshp2_vs_shid108, 189u,
            NULL, 0u, out, 512u, &out_len);
        CHECK(T, ok && out_len == 192u,
              "NFSHP2 shid=108 normalize failed (ok=%d out_len=%u)", ok, out_len);
        CHECK(T, validate_d3d9_vs_bytecode(out, out_len, &reason),
              "NFSHP2 shid=108 normalized bytecode failed validation: %s", reason);

        /* r2 is the lowest unused temp in shid=108; expect mov r2.xyz, r3 + m3x3 r3.xyz, r2, c5. */
        for (i = 1u; i + 6u < out_len; i++) {
            if (out[i] == D3D9_SHADER_OP_MOV &&
                out[i + 1u] == (D3D9_SHADER_PARAM_BIT |
                                (D3D9_SHADER_REG_TEMP << 28) |
                                D3D9_SHADER_WRITEMASK_XYZ | 2u) &&
                out[i + 2u] == 0x80e40003u &&
                out[i + 3u] == D3D9_SHADER_OP_M3X3 &&
                out[i + 4u] == (D3D9_SHADER_PARAM_BIT |
                                (D3D9_SHADER_REG_TEMP << 28) |
                                D3D9_SHADER_WRITEMASK_XYZ | 3u) &&
                out[i + 5u] == (D3D9_SHADER_PARAM_BIT |
                                (D3D9_SHADER_REG_TEMP << 28) |
                                (D3D9_SHADER_SWIZZLE_NONE <<
                                 D3D9_SHADER_SWIZZLE_SHIFT) | 2u) &&
                out[i + 6u] == 0xa0e40005u) {
                saw_mov_r2 = true;
                saw_m3x3_r3_r2 = true;
                break;
            }
        }
        CHECK(T, saw_mov_r2 && saw_m3x3_r3_r2,
              "NFSHP2 shid=108 expected mov r2.xyz, r3 + m3x3 r3.xyz, r2, c5");

        /* Capacity overflow returns false cleanly without writing past cap. */
        ok = vmsvga3d_d3d9_normalize_legacy_shader_bytecode(
            VMSVGA3D_D3D9_SHADER_STAGE_VERTEX, k_nfshp2_vs_shid108, 189u,
            NULL, 0u, out, 191u, &out_len);
        CHECK(T, !ok, "tight dst_capacity=191 must fail cleanly");
    }

    /* 2. All 5 matrix ops with dst == src0 (including zero swizzle on src0). */
    {
        const struct {
            uint32_t op;
            uint32_t dst_mask;
            uint32_t copy_mask;
            const char *name;
        } cases[] = {
            { D3D9_SHADER_OP_M4X4, D3D9_SHADER_WRITEMASK_ALL,
              D3D9_SHADER_WRITEMASK_ALL, "m4x4" },
            { D3D9_SHADER_OP_M4X3, D3D9_SHADER_WRITEMASK_XYZ,
              D3D9_SHADER_WRITEMASK_ALL, "m4x3" },
            { D3D9_SHADER_OP_M3X4, D3D9_SHADER_WRITEMASK_ALL,
              D3D9_SHADER_WRITEMASK_XYZ, "m3x4" },
            { D3D9_SHADER_OP_M3X3, D3D9_SHADER_WRITEMASK_XYZ,
              D3D9_SHADER_WRITEMASK_XYZ, "m3x3" },
            { D3D9_SHADER_OP_M3X2, D3D9_SHADER_WRITEMASK_XY,
              D3D9_SHADER_WRITEMASK_XYZ, "m3x2" },
        };
        size_t idx;

        for (idx = 0; idx < sizeof(cases) / sizeof(cases[0]); idx++) {
            /*
             * vs_1_1
             * dcl_position v0
             * mov r3, v0
             * <matop> r3.<mask>, r3 (zero swizzle), c4
             * mov oPos, r3
             */
            uint32_t raw[] = {
                0xfffe0101u,
                0x0000001fu, 0x80000000u, 0x900f0000u,
                D3D9_SHADER_OP_MOV, 0x800f0003u, 0x90e40000u,
                cases[idx].op,
                D3D9_SHADER_PARAM_BIT | (D3D9_SHADER_REG_TEMP << 28) |
                    cases[idx].dst_mask | 3u,
                D3D9_SHADER_PARAM_BIT | (D3D9_SHADER_REG_TEMP << 28) | 3u,
                0xa0e40004u,
                D3D9_SHADER_OP_MOV, 0xc00f0000u, 0x80e40003u,
                D3D9_SHADER_OP_END,
            };
            bool ok;

            CHECK(T,
                  !validate_d3d9_vs_bytecode(raw, sizeof(raw) / sizeof(raw[0]),
                                             &reason) &&
                      strcmp(reason, "matrix-dst-src0-alias") == 0,
                  "%s raw should fail with matrix-dst-src0-alias (got %s)",
                  cases[idx].name, reason);

            memset(out, 0, sizeof(out));
            ok = vmsvga3d_d3d9_normalize_legacy_shader_bytecode(
                VMSVGA3D_D3D9_SHADER_STAGE_VERTEX, raw,
                (uint32_t)(sizeof(raw) / sizeof(raw[0])), NULL, 0u,
                out, 512u, &out_len);
            CHECK(T, ok && out_len == (uint32_t)(sizeof(raw) / sizeof(raw[0])) + 3u,
                  "%s normalize failed (ok=%d out_len=%u)", cases[idx].name,
                  ok, out_len);
            CHECK(T, validate_d3d9_vs_bytecode(out, out_len, &reason),
                  "%s normalized failed validation: %s", cases[idx].name,
                  reason);
            /* Expect mov r0.<copy_mask>, r3.xyzw right at index 7. */
            CHECK(T,
                  out[7] == D3D9_SHADER_OP_MOV &&
                      out[8] == (D3D9_SHADER_PARAM_BIT |
                                 (D3D9_SHADER_REG_TEMP << 28) |
                                 cases[idx].copy_mask | 0u) &&
                      out[9] == (D3D9_SHADER_PARAM_BIT |
                                 (D3D9_SHADER_REG_TEMP << 28) |
                                 (D3D9_SHADER_SWIZZLE_NONE <<
                                  D3D9_SHADER_SWIZZLE_SHIFT) | 3u),
                  "%s emitted mov mismatch (op=0x%x dst=0x%x src=0x%x)",
                  cases[idx].name, out[7], out[8], out[9]);
        }
    }

    /*
     * 3. Register-pressure liveness fallback: all 12 temps r0..r11 referenced;
     *    after `m3x3 r3, r3, c5`, r7 is fully killed before any read while all
     *    other temps are read live. Must pick r7.
     */
    {
        uint32_t raw[128];
        uint32_t n = 0u;
        uint32_t r;
        bool ok;

        raw[n++] = 0xfffe0101u;
        raw[n++] = 0x0000001fu;
        raw[n++] = 0x80000000u;
        raw[n++] = 0x900f0000u;
        /* Initialize all 12 temps r0..r11 from v0. */
        for (r = 0u; r < 12u; r++) {
            raw[n++] = D3D9_SHADER_OP_MOV;
            raw[n++] = 0x800f0000u | r;
            raw[n++] = 0x90e40000u;
        }
        /* Aliasing m3x3 r3.xyz, r3.xyzw, c5.xyzw */
        raw[n++] = D3D9_SHADER_OP_M3X3;
        raw[n++] = 0x80070003u;
        raw[n++] = 0x80e40003u;
        raw[n++] = 0xa0e40005u;
        /* Kill r7 completely before any read of r7. */
        raw[n++] = D3D9_SHADER_OP_MOV;
        raw[n++] = 0x800f0007u;
        raw[n++] = 0x90e40000u;
        /* Read every other temp (0..6, 8..11) into oPos so only r7 is dead. */
        for (r = 0u; r < 12u; r++) {
            if (r == 7u) {
                continue;
            }
            raw[n++] = D3D9_SHADER_OP_ADD;
            raw[n++] = 0x800f0007u;
            raw[n++] = 0x80e40007u;
            raw[n++] = 0x80e40000u | r;
        }
        raw[n++] = D3D9_SHADER_OP_MOV;
        raw[n++] = 0xc00f0000u;
        raw[n++] = 0x80e40007u;
        raw[n++] = D3D9_SHADER_OP_END;

        memset(out, 0, sizeof(out));
        ok = vmsvga3d_d3d9_normalize_legacy_shader_bytecode(
            VMSVGA3D_D3D9_SHADER_STAGE_VERTEX, raw, n, NULL, 0u,
            out, 512u, &out_len);
        CHECK(T, ok && out_len == n + 3u,
              "liveness fallback normalize failed (ok=%d out_len=%u exp=%u)",
              ok, out_len, n + 3u);
        CHECK(T, validate_d3d9_vs_bytecode(out, out_len, &reason),
              "liveness fallback normalized failed validation: %s", reason);
        /* mov r7.xyz, r3.xyzw right after the 12 init movs (4 + 36 = 40). */
        CHECK(T,
              out[40] == D3D9_SHADER_OP_MOV &&
                  out[41] == (D3D9_SHADER_PARAM_BIT |
                              (D3D9_SHADER_REG_TEMP << 28) |
                              D3D9_SHADER_WRITEMASK_XYZ | 7u),
              "expected dead temp r7 (got op=0x%x dst=0x%x)", out[40], out[41]);
    }

    /* 4. vs_2_0 matrix alias emits SM2 mov with instruction length bits (2<<24). */
    {
        uint32_t raw[] = {
            0xfffe0200u,
            0x0200001fu, 0x80000000u, 0x900f0000u,
            D3D9_SHADER_OP_MOV | (2u << 24), 0x800f0003u, 0x90e40000u,
            D3D9_SHADER_OP_M3X3 | (3u << 24), 0x80070003u, 0x80e40003u, 0xa0e40005u,
            D3D9_SHADER_OP_MOV | (2u << 24), 0xc00f0000u, 0x80e40003u,
            D3D9_SHADER_OP_END,
        };
        bool ok;

        memset(out, 0, sizeof(out));
        ok = vmsvga3d_d3d9_normalize_legacy_shader_bytecode(
            VMSVGA3D_D3D9_SHADER_STAGE_VERTEX, raw,
            (uint32_t)(sizeof(raw) / sizeof(raw[0])), NULL, 0u,
            out, 512u, &out_len);
        CHECK(T, ok && out_len == (uint32_t)(sizeof(raw) / sizeof(raw[0])) + 3u,
              "vs_2_0 matrix alias normalize failed");
        CHECK(T, validate_d3d9_vs_bytecode(out, out_len, &reason),
              "vs_2_0 matrix alias failed validation: %s", reason);
        CHECK(T, out[7] == (D3D9_SHADER_OP_MOV | (2u << 24)),
              "vs_2_0 emitted mov missing length bits: 0x%08x", out[7]);
    }
}


static void test_d3d9_gb_invalidate_mob_coherence(void)
{
    const char *T = "d3d9_gb_invalidate_mob_coherence";
    const SVGA3dSurfaceAllFlags k_jetz_flags = 0x10040ULL;

    /*
     * 1. Hot Wheels: Jetz exact per-frame pattern:
     *    Triple-buffered 1024x768 SVGA3D_R5G6B5 backbuffers (sid=1..3).
     *    Each frame renders 3D (CLEAR + 324 draws), then performs 15 2D HEL
     *    HUD blits (INVALIDATE_GB_SURFACE + full UPDATE_GB_IMAGE without any
     *    explicit READBACK_GB_IMAGE). Exactly 1 flush per frame must occur.
     */
    {
        uint64_t stale[3] = {0u, 0u, 0u};
        uint32_t total_flushes = 0u;
        uint32_t frame;

        for (frame = 0u; frame < 10u; frame++) {
            uint32_t idx = frame % 3u;
            uint32_t draw;
            uint32_t blt;

            /* CLEAR + 324 DRAW_PRIMITIVES on subresource 0 */
            vmsvga3d_d3d9_mob_stale_mark_subresource(
                &stale[idx], true, SVGA3D_R5G6B5, k_jetz_flags, 0u, false,
                0u, 1u);
            for (draw = 0u; draw < 324u; draw++) {
                vmsvga3d_d3d9_mob_stale_mark_subresource(
                    &stale[idx], true, SVGA3D_R5G6B5, k_jetz_flags, 0u, false,
                    0u, 1u);
            }
            CHECK(T, stale[idx] == 1ULL,
                  "frame %u: expected stale bit 0 set, got 0x%" PRIx64,
                  frame, stale[idx]);

            /* 15 2D HUD blits: only blit #0 should flush */
            for (blt = 0u; blt < 15u; blt++) {
                uint64_t fmask = vmsvga3d_d3d9_mob_invalidate_flush_mask(
                    stale[idx], true, SVGA3D_R5G6B5, k_jetz_flags, 0u, false,
                    1u, true, 0u);
                if (blt == 0u) {
                    CHECK(T, fmask == 1ULL,
                          "frame %u blt 0: expected flush mask 0x1, got 0x%" PRIx64,
                          frame, fmask);
                    vmsvga3d_d3d9_mob_stale_clear_subresource(&stale[idx], 0u);
                    total_flushes++;
                } else {
                    CHECK(T, fmask == 0ULL,
                          "frame %u blt %u: expected no flush, got 0x%" PRIx64,
                          frame, blt, fmask);
                }
                /* DdUnlock emits full-image UPDATE_GB_IMAGE */
                vmsvga3d_d3d9_mob_stale_on_gb_update(&stale[idx], 0u, true);
            }
        }
        CHECK(T, total_flushes == 10u,
              "expected exactly 10 flushes across 10 frames (150 blts), got %u",
              total_flushes);
    }

    /*
     * 2. Explicit READBACK_GB_IMAGE clears stale bit; partial UPDATE_GB_IMAGE
     *    preserves stale bit; full UPDATE_GB_IMAGE clears stale bit.
     */
    {
        uint64_t stale = 0u;
        uint64_t fmask;

        vmsvga3d_d3d9_mob_stale_mark_subresource(
            &stale, true, SVGA3D_X8R8G8B8, k_jetz_flags, 0u, false, 0u, 1u);
        CHECK(T, stale == 1ULL, "expected stale=1 after write");

        /* Explicit readback clears bit -> later invalidate is a no-op */
        vmsvga3d_d3d9_mob_stale_clear_subresource(&stale, 0u);
        fmask = vmsvga3d_d3d9_mob_invalidate_flush_mask(
            stale, true, SVGA3D_X8R8G8B8, k_jetz_flags, 0u, false, 1u, true, 0u);
        CHECK(T, fmask == 0ULL, "expected no flush after explicit readback");

        /* Partial UPDATE_GB_IMAGE must preserve stale bit */
        vmsvga3d_d3d9_mob_stale_mark_subresource(
            &stale, true, SVGA3D_X8R8G8B8, k_jetz_flags, 0u, false, 0u, 1u);
        vmsvga3d_d3d9_mob_stale_on_gb_update(&stale, 0u, false);
        fmask = vmsvga3d_d3d9_mob_invalidate_flush_mask(
            stale, true, SVGA3D_X8R8G8B8, k_jetz_flags, 0u, false, 1u, true, 0u);
        CHECK(T, fmask == 1ULL, "partial update must preserve stale bit");

        /* Full UPDATE_GB_IMAGE must clear stale bit */
        vmsvga3d_d3d9_mob_stale_on_gb_update(&stale, 0u, true);
        fmask = vmsvga3d_d3d9_mob_invalidate_flush_mask(
            stale, true, SVGA3D_X8R8G8B8, k_jetz_flags, 0u, false, 1u, true, 0u);
        CHECK(T, fmask == 0ULL, "full update must clear stale bit");
    }

    /*
     * 3. Multi-subresource targeting (INVALIDATE_GB_IMAGE vs SURFACE) and
     *    64-subresource boundary safety.
     */
    {
        uint64_t stale = 0u;
        uint64_t fmask;

        vmsvga3d_d3d9_mob_stale_mark_subresource(
            &stale, true, SVGA3D_A8R8G8B8, 0u, 0u, false, 0u, 64u);
        vmsvga3d_d3d9_mob_stale_mark_subresource(
            &stale, true, SVGA3D_A8R8G8B8, 0u, 0u, false, 2u, 64u);
        vmsvga3d_d3d9_mob_stale_mark_subresource(
            &stale, true, SVGA3D_A8R8G8B8, 0u, 0u, false, 63u, 64u);
        /* Out-of-range subresource 64 must be safely ignored */
        vmsvga3d_d3d9_mob_stale_mark_subresource(
            &stale, true, SVGA3D_A8R8G8B8, 0u, 0u, false, 64u, 70u);
        CHECK(T, stale == ((1ULL << 0) | (1ULL << 2) | (1ULL << 63)),
              "unexpected multi-subresource mask 0x%" PRIx64, stale);

        /* Single-subresource invalidate hits only sub 2 */
        fmask = vmsvga3d_d3d9_mob_invalidate_flush_mask(
            stale, true, SVGA3D_A8R8G8B8, 0u, 0u, false, 64u, false, 2u);
        CHECK(T, fmask == (1ULL << 2),
              "single invalidate sub=2 got 0x%" PRIx64, fmask);
        vmsvga3d_d3d9_mob_stale_clear_subresource(&stale, 2u);

        /* Clean subresource 1 yields 0 */
        fmask = vmsvga3d_d3d9_mob_invalidate_flush_mask(
            stale, true, SVGA3D_A8R8G8B8, 0u, 0u, false, 64u, false, 1u);
        CHECK(T, fmask == 0ULL, "clean sub=1 yielded 0x%" PRIx64, fmask);

        /* Entire-surface invalidate flushes remaining {0, 63} */
        fmask = vmsvga3d_d3d9_mob_invalidate_flush_mask(
            stale, true, SVGA3D_A8R8G8B8, 0u, 0u, false, 64u, true, 0u);
        CHECK(T, fmask == ((1ULL << 0) | (1ULL << 63)),
              "entire invalidate remaining got 0x%" PRIx64, fmask);

        /* Subresource >= mip_count must be masked out */
        fmask = vmsvga3d_d3d9_mob_invalidate_flush_mask(
            stale, true, SVGA3D_A8R8G8B8, 0u, 0u, false, 4u, true, 0u);
        CHECK(T, fmask == (1ULL << 0),
              "mip_count=4 clamp got 0x%" PRIx64, fmask);
    }

    /*
     * 4. Strict exclusions: SVGA3D_BUFFER, depth/stencil formats & flags,
     *    non-guest-backed, MSAA, and D3D11/vGPU10-resident surfaces.
     */
    {
        static const SVGA3dSurfaceFormat k_ds_formats[] = {
            SVGA3D_Z_D16, SVGA3D_Z_D24S8, SVGA3D_Z_D24X8, SVGA3D_Z_D32,
            SVGA3D_Z_D15S1, SVGA3D_Z_DF16, SVGA3D_Z_DF24, SVGA3D_Z_D24S8_INT,
            SVGA3D_D16_UNORM, SVGA3D_D24_UNORM_S8_UINT, SVGA3D_D32_FLOAT,
            SVGA3D_D32_FLOAT_S8X24_UINT,
        };
        uint32_t i;
        uint64_t stale = 0u;

        /* Vertex/index buffer (PES 3 path) */
        vmsvga3d_d3d9_mob_stale_mark_subresource(
            &stale, true, SVGA3D_BUFFER, 0u, 0u, false, 0u, 1u);
        CHECK(T, stale == 0ULL, "SVGA3D_BUFFER must never be marked stale");
        CHECK(T, vmsvga3d_d3d9_mob_invalidate_flush_mask(
                     1ULL, true, SVGA3D_BUFFER, 0u, 0u, false, 1u, true, 0u) == 0ULL,
              "SVGA3D_BUFFER must never flush on invalidate");

        /* Depth/stencil formats */
        for (i = 0u; i < (uint32_t)(sizeof(k_ds_formats) / sizeof(k_ds_formats[0])); i++) {
            stale = 0u;
            vmsvga3d_d3d9_mob_stale_mark_subresource(
                &stale, true, k_ds_formats[i], 0u, 0u, false, 0u, 1u);
            CHECK(T, stale == 0ULL, "depth format %u must not be marked stale",
                  (unsigned)k_ds_formats[i]);
            CHECK(T, vmsvga3d_d3d9_mob_invalidate_flush_mask(
                         1ULL, true, k_ds_formats[i], 0u, 0u, false, 1u, true, 0u) == 0ULL,
                  "depth format %u must never flush", (unsigned)k_ds_formats[i]);
        }

        /* Depth/stencil flags on color format */
        CHECK(T, !vmsvga3d_d3d9_mob_color_coherence_eligible(
                     true, SVGA3D_R5G6B5, SVGA3D_SURFACE_HINT_DEPTHSTENCIL, 0u, false),
              "HINT_DEPTHSTENCIL must be ineligible");
        CHECK(T, !vmsvga3d_d3d9_mob_color_coherence_eligible(
                     true, SVGA3D_R5G6B5, SVGA3D_SURFACE_BIND_DEPTH_STENCIL, 0u, false),
              "BIND_DEPTH_STENCIL must be ineligible");

        /* Non-guest-backed, MSAA, D3D11-resident */
        CHECK(T, !vmsvga3d_d3d9_mob_color_coherence_eligible(
                     false, SVGA3D_R5G6B5, 0u, 0u, false),
              "non-guest-backed must be ineligible");
        CHECK(T, !vmsvga3d_d3d9_mob_color_coherence_eligible(
                     true, SVGA3D_R5G6B5, 0u, 4u, false),
              "MSAA surface must be ineligible");
        CHECK(T, !vmsvga3d_d3d9_mob_color_coherence_eligible(
                     true, SVGA3D_R5G6B5, 0u, 0u, true),
              "D3D11-resident surface must be ineligible");
        /* Even if stale bit was previously set, D3D11 residency suppresses flush */
        CHECK(T, vmsvga3d_d3d9_mob_invalidate_flush_mask(
                     1ULL, true, SVGA3D_R5G6B5, 0u, 0u, true, 1u, true, 0u) == 0ULL,
              "D3D11-resident surface must never flush");

        /* 3D volume textures (explicit or normalized implicit vGPU9) cannot be
         * D3D9 render targets and must never flush on INVALIDATE_GB_*. */
        {
            SVGA3dSurfaceAllFlags vol_flags =
                vmsvga3d_surface_normalize_volume_flags(
                    SVGA3D_SURFACE_HINT_TEXTURE, SVGA3D_A8R8G8B8, 16u, 1u);
            stale = 0u;
            CHECK(T, !vmsvga3d_d3d9_mob_color_coherence_eligible(
                         true, SVGA3D_A8R8G8B8, SVGA3D_SURFACE_VOLUME, 0u, false),
                  "explicit VOLUME surface must be ineligible");
            CHECK(T, !vmsvga3d_d3d9_mob_color_coherence_eligible(
                         true, SVGA3D_A8R8G8B8, vol_flags, 0u, false),
                  "normalized implicit VOLUME surface must be ineligible");
            vmsvga3d_d3d9_mob_stale_mark_subresource(
                &stale, true, SVGA3D_A8R8G8B8, vol_flags, 0u, false, 0u, 4u);
            CHECK(T, stale == 0ULL, "VOLUME surface must never be marked stale");
            CHECK(T, vmsvga3d_d3d9_mob_invalidate_flush_mask(
                         1ULL, true, SVGA3D_A8R8G8B8, vol_flags, 0u, false,
                         4u, true, 0u) == 0ULL,
                  "VOLUME surface must never flush on invalidate");
        }

        /* BIND_GB_SURFACE / COND_BIND_GB_SURFACE MOB changes must drop stale
         * tracking from the previous MOB so a following INVALIDATE_GB_* cannot
         * overwrite a newly bound MOB with old GPU contents. */
        {
            uint64_t bind_stale = (1ULL << 0) | (1ULL << 2);
            /* Re-binding the exact same MOB preserves stale bits. */
            vmsvga3d_d3d9_mob_stale_on_gb_bind(&bind_stale, 42u, 42u);
            CHECK(T, bind_stale == ((1ULL << 0) | (1ULL << 2)),
                  "same-MOB rebind must preserve stale mask");
            /* Re-binding to a different MOB clears stale bits. */
            vmsvga3d_d3d9_mob_stale_on_gb_bind(&bind_stale, 42u, 99u);
            CHECK(T, bind_stale == 0ULL,
                  "different-MOB rebind must clear stale mask");
            CHECK(T, vmsvga3d_d3d9_mob_invalidate_flush_mask(
                         bind_stale, true, SVGA3D_A8R8G8B8, 0u, 0u, false,
                         4u, true, 0u) == 0ULL,
                  "invalidate after rebind must not flush into new MOB");
            /* Unbinding to SVGA3D_INVALID_ID clears stale bits. */
            bind_stale = (1ULL << 0);
            vmsvga3d_d3d9_mob_stale_on_gb_bind(&bind_stale, 99u, SVGA3D_INVALID_ID);
            CHECK(T, bind_stale == 0ULL,
                  "unbind to SVGA3D_INVALID_ID must clear stale mask");
        }
    }

    /*
     * 5. Randomized differential model across 8 subresources (2000 ops):
     *    Verify guest MOB always observes current GPU contents on invalidate
     *    and never triggers redundant flushes for clean subresources.
     */
    {
        uint64_t rng = g_seed ^ 0xD3D9C0BE01ULL;
        uint64_t stale = 0u;
        uint32_t gpu_val[8] = {0};
        uint32_t mob_val[8] = {0};
        uint32_t step;

        for (step = 0u; step < 2000u; step++) {
            uint32_t op = (uint32_t)(xorshift64(&rng) % 7u);
            uint32_t sub = (uint32_t)(xorshift64(&rng) & 7u);
            uint32_t next_val = step + 1u;

            if (op == 0u || op == 1u) {
                /* D3D9 draw / clear / surface_copy writes GPU */
                gpu_val[sub] = next_val;
                vmsvga3d_d3d9_mob_stale_mark_subresource(
                    &stale, true, SVGA3D_R5G6B5, k_jetz_flags, 0u, false,
                    sub, 8u);
            } else if (op == 2u) {
                /* Explicit READBACK_GB_IMAGE */
                mob_val[sub] = gpu_val[sub];
                vmsvga3d_d3d9_mob_stale_clear_subresource(&stale, sub);
            } else if (op == 3u) {
                /* Full UPDATE_GB_IMAGE: guest MOB overwrites GPU */
                mob_val[sub] = next_val;
                gpu_val[sub] = mob_val[sub];
                vmsvga3d_d3d9_mob_stale_on_gb_update(&stale, sub, true);
            } else if (op == 4u) {
                /* Partial UPDATE_GB_IMAGE: MOB differs outside box */
                vmsvga3d_d3d9_mob_stale_on_gb_update(&stale, sub, false);
            } else {
                /* INVALIDATE_GB_SURFACE (op==5) or INVALIDATE_GB_IMAGE (op==6) */
                bool entire = (op == 5u);
                uint64_t fmask = vmsvga3d_d3d9_mob_invalidate_flush_mask(
                    stale, true, SVGA3D_R5G6B5, k_jetz_flags, 0u, false,
                    8u, entire, sub);
                uint32_t s_idx;

                for (s_idx = 0u; s_idx < 8u; s_idx++) {
                    if ((fmask & (1ULL << s_idx)) != 0ULL) {
                        CHECK(T, (stale & (1ULL << s_idx)) != 0ULL,
                              "step %u: flushed non-stale sub %u", step, s_idx);
                        mob_val[s_idx] = gpu_val[s_idx];
                        vmsvga3d_d3d9_mob_stale_clear_subresource(&stale, s_idx);
                    }
                }

                if (entire) {
                    for (s_idx = 0u; s_idx < 8u; s_idx++) {
                        CHECK(T, mob_val[s_idx] == gpu_val[s_idx],
                              "step %u: entire invalidate left sub %u stale (mob=%u gpu=%u)",
                              step, s_idx, mob_val[s_idx], gpu_val[s_idx]);
                    }
                } else {
                    CHECK(T, mob_val[sub] == gpu_val[sub],
                          "step %u: single invalidate left sub %u stale (mob=%u gpu=%u)",
                          step, sub, mob_val[sub], gpu_val[sub]);
                }
            }
        }
    }
}


static void test_cubemap_volume_dirty_mark_and_implicit_volume(void)
{
    const char *T = "cubemap_volume_dirty_and_implicit_volume";

    /*
     * 1. vGPU9 implicit 3D volume texture (Call of Duty 2 D3D9 modelLighting):
     *    Windows XP vmx_fb.dll defines D3D9 CreateVolumeTexture surfaces with
     *    base.depth > 1 without setting SVGA3D_SURFACE_VOLUME (1 << 15).
     */
    {
        const SVGA3dSurfaceAllFlags vgpu9_vol_flags =
            SVGA3D_SURFACE_HINT_TEXTURE | SVGA3D_SURFACE_HINT_STATIC;
        SVGA3dSurfaceAllFlags normalized;
        VMSVGA3DD3D9SurfaceInfo sinfo;
        VMSVGA3DD3D9ResourceCaps caps = { 0 };
        VMSVGA3DD3D9ResourcePlan plan;

        CHECK(T, vmsvga3d_surface_is_implicit_volume(
                     vgpu9_vol_flags, SVGA3D_A8R8G8B8, 4u, 1u),
              "vGPU9 depth>1 texture must be detected as implicit volume");
        CHECK(T, vmsvga3d_surface_base_size_valid(
                     vgpu9_vol_flags, SVGA3D_A8R8G8B8, 32u, 32u, 4u, 1u),
              "vGPU9 implicit volume 32x32x4 must be accepted");
        CHECK(T, vmsvga3d_surface_base_size_valid(
                     vgpu9_vol_flags, SVGA3D_A8R8G8B8, 2048u, 2048u, 2048u, 1u),
              "vGPU9 implicit volume at 2048^3 limit must be accepted");
        CHECK(T, !vmsvga3d_surface_base_size_valid(
                     vgpu9_vol_flags, SVGA3D_A8R8G8B8, 2049u, 32u, 4u, 1u),
              "vGPU9 implicit volume > 2048 width must be rejected");
        CHECK(T, !vmsvga3d_surface_base_size_valid(
                     vgpu9_vol_flags, SVGA3D_A8R8G8B8, 32u, 32u, 2049u, 1u),
              "vGPU9 implicit volume > 2048 depth must be rejected");

        normalized = vmsvga3d_surface_normalize_volume_flags(
            vgpu9_vol_flags, SVGA3D_A8R8G8B8, 4u, 1u);
        CHECK(T, (normalized & SVGA3D_SURFACE_VOLUME) != 0,
              "normalized implicit volume must include SVGA3D_SURFACE_VOLUME");
        CHECK(T, (normalized & vgpu9_vol_flags) == vgpu9_vol_flags,
              "normalized implicit volume must preserve existing guest flags");

        /* Resource planning must produce D3D9 VOLUME_TEXTURE + SYSTEMMEM bounce */
        memset(&sinfo, 0, sizeof(sinfo));
        memset(&plan, 0, sizeof(plan));
        sinfo.surface_flags = (SVGA3dSurface1Flags)normalized;
        sinfo.format = SVGA3D_A8R8G8B8;
        sinfo.size.width = 32u;
        sinfo.size.height = 32u;
        sinfo.size.depth = 4u;
        sinfo.mip_levels = 1u;
        CHECK(T, vmsvga3d_d3d9_resource_plan(
                     &sinfo, VMSVGA3D_D3D9_RESOURCE_USE_TEXTURE, &caps, &plan),
              "D3D9 resource plan for normalized volume texture must succeed");
        CHECK(T, plan.primary.resource_type == D3D9_RTYPE_VOLUME_TEXTURE,
              "primary resource_type must be VOLUME_TEXTURE (got %u)",
              plan.primary.resource_type);
        CHECK(T, plan.has_bounce && plan.bounce.valid &&
                     plan.bounce.resource_type == D3D9_RTYPE_VOLUME_TEXTURE &&
                     plan.bounce.pool == D3D9_POOL_SYSTEMMEM &&
                     plan.bounce.depth == 4u,
              "volume texture plan must include SYSTEMMEM volume bounce");
    }

    /*
     * 2. Explicit volume, 2D, 1D, buffer, and invalid combinations:
     */
    {
        /* Explicit SVGA3D_SURFACE_VOLUME with depth == 1 or depth > 1 */
        CHECK(T, !vmsvga3d_surface_is_implicit_volume(
                     SVGA3D_SURFACE_VOLUME, SVGA3D_A8R8G8B8, 1u, 1u),
              "depth==1 is not implicit volume");
        CHECK(T, vmsvga3d_surface_base_size_valid(
                     SVGA3D_SURFACE_VOLUME, SVGA3D_A8R8G8B8, 16u, 16u, 1u, 1u),
              "explicit volume with depth==1 must be valid");
        CHECK(T, vmsvga3d_surface_base_size_valid(
                     SVGA3D_SURFACE_VOLUME, SVGA3D_A8R8G8B8, 16u, 16u, 16u, 1u),
              "explicit volume with depth==16 must be valid");
        CHECK(T, !vmsvga3d_surface_base_size_valid(
                     SVGA3D_SURFACE_VOLUME, SVGA3D_A8R8G8B8, 16u, 2049u, 4u, 1u),
              "explicit volume > 2048 height must be rejected");

        /* Incompatible flags with depth > 1 or SVGA3D_SURFACE_VOLUME */
        CHECK(T, !vmsvga3d_surface_is_implicit_volume(
                     SVGA3D_SURFACE_CUBEMAP, SVGA3D_A8R8G8B8, 4u, 1u),
              "cubemap must not be implicit volume");
        CHECK(T, !vmsvga3d_surface_base_size_valid(
                     SVGA3D_SURFACE_CUBEMAP, SVGA3D_A8R8G8B8, 64u, 64u, 4u, 6u),
              "cubemap with depth>1 must be rejected");
        CHECK(T, !vmsvga3d_surface_base_size_valid(
                     SVGA3D_SURFACE_1D, SVGA3D_A8R8G8B8, 64u, 1u, 4u, 1u),
              "1D surface with depth>1 must be rejected");
        CHECK(T, !vmsvga3d_surface_base_size_valid(
                     SVGA3D_SURFACE_ARRAY, SVGA3D_A8R8G8B8, 64u, 64u, 4u, 2u),
              "array surface with depth>1 must be rejected");
        CHECK(T, !vmsvga3d_surface_base_size_valid(
                     SVGA3D_SURFACE_HINT_TEXTURE, SVGA3D_A8R8G8B8, 64u, 64u, 4u, 2u),
              "multi-element array with depth>1 must be rejected");
        CHECK(T, !vmsvga3d_surface_base_size_valid(
                     SVGA3D_SURFACE_SCREENTARGET, SVGA3D_X8R8G8B8, 64u, 64u, 4u, 1u),
              "screentarget with depth>1 must be rejected");
        CHECK(T, !vmsvga3d_surface_base_size_valid(
                     SVGA3D_SURFACE_VOLUME | SVGA3D_SURFACE_CUBEMAP,
                     SVGA3D_A8R8G8B8, 64u, 64u, 4u, 1u),
              "volume+cubemap must be rejected");
        CHECK(T, !vmsvga3d_surface_base_size_valid(
                     SVGA3D_SURFACE_VOLUME, SVGA3D_A8R8G8B8, 64u, 64u, 4u, 2u),
              "volume with array_elements>1 must be rejected");

        /* Normal 2D, 1D, zero dims, and SVGA3D_BUFFER */
        CHECK(T, vmsvga3d_surface_normalize_volume_flags(
                     SVGA3D_SURFACE_HINT_TEXTURE, SVGA3D_A8R8G8B8, 1u, 1u) ==
                     SVGA3D_SURFACE_HINT_TEXTURE,
              "2D depth==1 surface flags must stay unchanged");
        CHECK(T, vmsvga3d_surface_base_size_valid(
                     SVGA3D_SURFACE_HINT_TEXTURE, SVGA3D_A8R8G8B8,
                     16384u, 16384u, 1u, 1u),
              "2D texture at 16384x16384x1 must be valid");
        CHECK(T, !vmsvga3d_surface_base_size_valid(
                     SVGA3D_SURFACE_HINT_TEXTURE, SVGA3D_A8R8G8B8,
                     16385u, 64u, 1u, 1u),
              "2D texture > 16384 width must be rejected");
        CHECK(T, vmsvga3d_surface_base_size_valid(
                     SVGA3D_SURFACE_1D, SVGA3D_A8R8G8B8, 4096u, 1u, 1u, 1u),
              "1D texture 4096x1x1 must be valid");
        CHECK(T, !vmsvga3d_surface_base_size_valid(
                     SVGA3D_SURFACE_1D, SVGA3D_A8R8G8B8, 4096u, 2u, 1u, 1u),
              "1D texture height>1 must be rejected");
        CHECK(T, !vmsvga3d_surface_base_size_valid(
                     0u, SVGA3D_A8R8G8B8, 0u, 64u, 1u, 1u) &&
                     !vmsvga3d_surface_base_size_valid(
                         0u, SVGA3D_A8R8G8B8, 64u, 0u, 1u, 1u) &&
                     !vmsvga3d_surface_base_size_valid(
                         0u, SVGA3D_A8R8G8B8, 64u, 64u, 0u, 1u),
              "zero dimension must be rejected");
        CHECK(T, !vmsvga3d_surface_is_implicit_volume(
                     SVGA3D_SURFACE_HINT_VERTEXBUFFER, SVGA3D_BUFFER, 4u, 1u),
              "SVGA3D_BUFFER must never be treated as implicit volume");
        CHECK(T, vmsvga3d_surface_base_size_valid(
                     SVGA3D_SURFACE_HINT_VERTEXBUFFER, SVGA3D_BUFFER,
                     4194304u, 1u, 1u, 1u),
              "SVGA3D_BUFFER large byte width must be valid");
    }

    /*
     * 3. Cubemap & volume SYSTEMMEM dirty-mark policy (CoD2 1024x1024 11-mip
     *    DXT1 skybox cubemap + multi-mip volume textures):
     */
    {
        uint32_t level;
        uint32_t face = 99u;
        uint32_t mip = 99u;

        /* 11-mip cubemap (66 subresources, exact CoD2 skybox geometry) */
        for (level = 0u; level < 66u; level++) {
            uint32_t exp_face = level / 11u;
            uint32_t exp_mip = level % 11u;
            bool need = vmsvga3d_d3d9_upload_requires_dirty_mark(
                VMSVGA3D_D3D9_HOST_RESOURCE_CUBE_TEXTURE, 11u, level,
                &face, &mip);
            CHECK(T, face == exp_face && mip == exp_mip,
                  "cube11 level=%u decoded (%u,%u) expected (%u,%u)",
                  level, face, mip, exp_face, exp_mip);
            CHECK(T, need == (exp_mip > 0u),
                  "cube11 level=%u (face=%u mip=%u) dirty=%d expected=%d",
                  level, exp_face, exp_mip, need ? 1 : 0,
                  exp_mip > 0u ? 1 : 0);
        }
        /* Out-of-range cubemap subresource and zero mip levels */
        CHECK(T, !vmsvga3d_d3d9_upload_requires_dirty_mark(
                     VMSVGA3D_D3D9_HOST_RESOURCE_CUBE_TEXTURE, 11u, 66u,
                     &face, &mip),
              "cube11 out-of-range level=66 must return false");
        CHECK(T, !vmsvga3d_d3d9_upload_requires_dirty_mark(
                     VMSVGA3D_D3D9_HOST_RESOURCE_CUBE_TEXTURE, 0u, 0u,
                     &face, &mip),
              "cube d3d9_levels==0 must return false");

        /* Single-mip cubemap (6 subresources): mip is always 0 */
        for (level = 0u; level < 6u; level++) {
            CHECK(T, !vmsvga3d_d3d9_upload_requires_dirty_mark(
                         VMSVGA3D_D3D9_HOST_RESOURCE_CUBE_TEXTURE, 1u, level,
                         &face, &mip),
                  "1-mip cubemap face=%u should not require extra dirty mark",
                  level);
            CHECK(T, face == level && mip == 0u,
                  "1-mip cubemap decoded (%u,%u) expected (%u,0)",
                  face, mip, level);
        }

        /* 5-mip volume texture */
        for (level = 0u; level < 5u; level++) {
            bool need = vmsvga3d_d3d9_upload_requires_dirty_mark(
                VMSVGA3D_D3D9_HOST_RESOURCE_VOLUME_TEXTURE, 5u, level,
                &face, &mip);
            CHECK(T, face == 0u && mip == level,
                  "vol5 level=%u decoded (%u,%u)", level, face, mip);
            CHECK(T, need == (level > 0u),
                  "vol5 level=%u dirty=%d expected=%d",
                  level, need ? 1 : 0, level > 0u ? 1 : 0);
        }
        CHECK(T, !vmsvga3d_d3d9_upload_requires_dirty_mark(
                     VMSVGA3D_D3D9_HOST_RESOURCE_VOLUME_TEXTURE, 5u, 5u,
                     NULL, NULL),
              "vol5 out-of-range level=5 must return false");

        /* Non-UpdateTexture resource types never need dirty marks */
        CHECK(T, !vmsvga3d_d3d9_upload_requires_dirty_mark(
                     VMSVGA3D_D3D9_HOST_RESOURCE_TEXTURE, 11u, 3u, NULL, NULL),
              "2D texture (UpdateSurface) must not request dirty mark");
        CHECK(T, !vmsvga3d_d3d9_upload_requires_dirty_mark(
                     VMSVGA3D_D3D9_HOST_RESOURCE_SURFACE, 1u, 0u, NULL, NULL),
              "surface must not request dirty mark");
        CHECK(T, !vmsvga3d_d3d9_upload_requires_dirty_mark(
                     VMSVGA3D_D3D9_HOST_RESOURCE_VERTEX_BUFFER, 1u, 0u,
                     NULL, NULL),
              "vertex buffer must not request dirty mark");
        CHECK(T, !vmsvga3d_d3d9_upload_requires_dirty_mark(
                     VMSVGA3D_D3D9_HOST_RESOURCE_INDEX_BUFFER, 1u, 0u,
                     NULL, NULL),
              "index buffer must not request dirty mark");
    }

    /*
     * 4. Randomized invariant stress test across surface flags/dims/levels:
     */
    {
        uint64_t rng = g_seed ^ 0xC0D2C0BE02ULL;
        const SVGA3dSurfaceAllFlags flag_pool[] = {
            0u,
            SVGA3D_SURFACE_HINT_TEXTURE,
            SVGA3D_SURFACE_HINT_TEXTURE | SVGA3D_SURFACE_HINT_STATIC,
            SVGA3D_SURFACE_VOLUME,
            SVGA3D_SURFACE_VOLUME | SVGA3D_SURFACE_HINT_TEXTURE,
            SVGA3D_SURFACE_CUBEMAP,
            SVGA3D_SURFACE_1D,
            SVGA3D_SURFACE_ARRAY,
            SVGA3D_SURFACE_SCREENTARGET,
        };
        uint32_t iter;

        for (iter = 0u; iter < 2000u; iter++) {
            SVGA3dSurfaceAllFlags fl =
                flag_pool[xorshift64(&rng) % (sizeof(flag_pool) / sizeof(flag_pool[0]))];
            SVGA3dSurfaceFormat fmt =
                (xorshift64(&rng) & 7u) == 0u ? SVGA3D_BUFFER : SVGA3D_A8R8G8B8;
            uint32_t w = (uint32_t)(xorshift64(&rng) % 2100u);
            uint32_t h = (uint32_t)(xorshift64(&rng) % 2100u);
            uint32_t d = (uint32_t)(xorshift64(&rng) % 2100u);
            uint32_t arr = (uint32_t)(1u + (xorshift64(&rng) % 3u));
            bool implicit = vmsvga3d_surface_is_implicit_volume(fl, fmt, d, arr);
            SVGA3dSurfaceAllFlags norm =
                vmsvga3d_surface_normalize_volume_flags(fl, fmt, d, arr);
            bool valid_raw =
                vmsvga3d_surface_base_size_valid(fl, fmt, w, h, d, arr);
            bool valid_norm =
                vmsvga3d_surface_base_size_valid(norm, fmt, w, h, d, arr);

            /* Normalization must be idempotent and preserve validity */
            CHECK(T, valid_raw == valid_norm,
                  "iter=%u: normalization changed base-size validity", iter);
            CHECK(T, vmsvga3d_surface_normalize_volume_flags(norm, fmt, d, arr) == norm,
                  "iter=%u: volume flag normalization must be idempotent", iter);
            if (implicit) {
                CHECK(T, (norm & SVGA3D_SURFACE_VOLUME) != 0 && d > 1u &&
                             arr == 1u && fmt != SVGA3D_BUFFER,
                      "iter=%u: implicit volume invariant violated", iter);
            }
            if (valid_raw && fmt != SVGA3D_BUFFER && d > 1u) {
                CHECK(T, (norm & SVGA3D_SURFACE_VOLUME) != 0 && arr == 1u &&
                             w <= 2048u && h <= 2048u && d <= 2048u,
                      "iter=%u: valid depth>1 non-buffer must be normalized volume <=2048",
                      iter);
            }
        }
    }
}

static void test_d3d9_gb_update_preserve_policy(void)
{
    static const char T[] = "d3d9_gb_update_preserve";
    const SVGA3dSurfaceAllFlags k_tex_flags = SVGA3D_SURFACE_HINT_TEXTURE;
    const SVGA3dSurfaceAllFlags k_rt_flags =
        SVGA3D_SURFACE_HINT_TEXTURE | SVGA3D_SURFACE_HINT_RENDERTARGET;
    const SVGA3dSurfaceAllFlags k_ds_flags =
        SVGA3D_SURFACE_HINT_DEPTHSTENCIL | SVGA3D_SURFACE_BIND_DEPTH_STENCIL;
    uint64_t stale = 0u;
    uint32_t iter;

    /* Non-GPU-written texture (e.g. Battlefield 2 dynamic HUD font atlas):
     * partial updates must skip full-surface preserve readbacks. */
    CHECK(T, !vmsvga3d_d3d9_gb_update_needs_preserve(
                 stale, true, SVGA3D_X8R8G8B8, k_tex_flags, 0u, false,
                 1u, 0u, false),
          "clean partial texture update must not require preserve");

    /* Full-image update never requires preserve, even when stale or ineligible. */
    CHECK(T, !vmsvga3d_d3d9_gb_update_needs_preserve(
                 UINT64_MAX, true, SVGA3D_X8R8G8B8, k_rt_flags, 0u, false,
                 1u, 0u, true),
          "full-image stale RT update must not require preserve");
    CHECK(T, !vmsvga3d_d3d9_gb_update_needs_preserve(
                 0u, true, SVGA3D_X8R8G8B8, k_rt_flags, 4u, false,
                 1u, 0u, true),
          "full-image MSAA update must not require preserve");

    /* GPU color write marks subresource stale: partial update MUST preserve,
     * and unrelated subresources remain preserve-free. */
    vmsvga3d_d3d9_mob_stale_mark_subresource(
        &stale, true, SVGA3D_X8R8G8B8, k_rt_flags, 0u, false, 1u, 4u);
    CHECK(T, !vmsvga3d_d3d9_gb_update_needs_preserve(
                 stale, true, SVGA3D_X8R8G8B8, k_rt_flags, 0u, false,
                 4u, 0u, false),
          "clean mip 0 must not require preserve when only mip 1 is stale");
    CHECK(T, vmsvga3d_d3d9_gb_update_needs_preserve(
                 stale, true, SVGA3D_X8R8G8B8, k_rt_flags, 0u, false,
                 4u, 1u, false),
          "stale mip 1 must require preserve on partial update");

    /* Partial update keeps stale bit set; full update or readback clears it. */
    vmsvga3d_d3d9_mob_stale_on_gb_update(&stale, 1u, false);
    CHECK(T, vmsvga3d_d3d9_gb_update_needs_preserve(
                 stale, true, SVGA3D_X8R8G8B8, k_rt_flags, 0u, false,
                 4u, 1u, false),
          "partial update must keep stale bit set");
    vmsvga3d_d3d9_mob_stale_on_gb_update(&stale, 1u, true);
    CHECK(T, !vmsvga3d_d3d9_gb_update_needs_preserve(
                 stale, true, SVGA3D_X8R8G8B8, k_rt_flags, 0u, false,
                 4u, 1u, false),
          "full update must clear stale bit and drop preserve requirement");

    /* MOB rebind clears stale mask so old-MOB pixels are not preserved. */
    vmsvga3d_d3d9_mob_stale_mark_subresource(
        &stale, true, SVGA3D_X8R8G8B8, k_rt_flags, 0u, false, 0u, 1u);
    vmsvga3d_d3d9_mob_stale_on_gb_bind(&stale, 10u, 11u);
    CHECK(T, !vmsvga3d_d3d9_gb_update_needs_preserve(
                 stale, true, SVGA3D_X8R8G8B8, k_rt_flags, 0u, false,
                 1u, 0u, false),
          "MOB rebind must clear stale mask");

    /* Ineligible / out-of-range subresources must preserve conservatively. */
    CHECK(T, vmsvga3d_d3d9_gb_update_needs_preserve(
                 0u, false, SVGA3D_X8R8G8B8, k_tex_flags, 0u, false,
                 1u, 0u, false),
          "non-guest-backed partial update must preserve conservatively");
    CHECK(T, vmsvga3d_d3d9_gb_update_needs_preserve(
                 0u, true, SVGA3D_X8R8G8B8, k_tex_flags, 4u, false,
                 1u, 0u, false),
          "MSAA partial update must preserve conservatively");
    CHECK(T, vmsvga3d_d3d9_gb_update_needs_preserve(
                 0u, true, SVGA3D_Z_D24S8, k_ds_flags, 0u, false,
                 1u, 0u, false),
          "depth-stencil partial update must preserve conservatively");
    CHECK(T, vmsvga3d_d3d9_gb_update_needs_preserve(
                 0u, true, SVGA3D_X8R8G8B8, k_tex_flags | SVGA3D_SURFACE_VOLUME,
                 0u, false, 1u, 0u, false),
          "volume partial update must preserve conservatively");
    CHECK(T, vmsvga3d_d3d9_gb_update_needs_preserve(
                 0u, true, SVGA3D_X8R8G8B8, k_tex_flags, 0u, false,
                 66u, 64u, false),
          "subresource >= 64 partial update must preserve conservatively");
    CHECK(T, vmsvga3d_d3d9_gb_update_needs_preserve(
                 0u, true, SVGA3D_X8R8G8B8, k_tex_flags, 0u, false,
                 2u, 2u, false),
          "subresource >= mip_count partial update must preserve conservatively");

    /* Differential property check across 2,000 random surface states. */
    {
        uint64_t rng = g_seed ^ UINT64_C(0x9e3779b97f4a7c15);
        for (iter = 0u; iter < 2000u; iter++) {
            bool gb = (xorshift64(&rng) & 1u) != 0u;
            bool d3d11 = (xorshift64(&rng) & 7u) == 0u;
            bool full = (xorshift64(&rng) & 3u) == 0u;
            uint32_t msaa = (xorshift64(&rng) & 3u) == 0u ? 4u : 0u;
            uint32_t mips = 1u + (uint32_t)(xorshift64(&rng) % 70u);
            uint32_t sub = (uint32_t)(xorshift64(&rng) % (mips + 2u));
            uint64_t mask = xorshift64(&rng);
            SVGA3dSurfaceAllFlags flags =
                (xorshift64(&rng) & 3u) == 0u
                    ? (k_tex_flags | SVGA3D_SURFACE_VOLUME)
                    : k_tex_flags;
            bool got = vmsvga3d_d3d9_gb_update_needs_preserve(
                mask, gb, SVGA3D_X8R8G8B8, flags, msaa, d3d11, mips, sub, full);
            bool eligible = vmsvga3d_d3d9_mob_color_coherence_eligible(
                gb, SVGA3D_X8R8G8B8, flags, msaa, d3d11);
            bool expected = !full &&
                (!eligible || sub >= 64u || sub >= mips ||
                 ((mask >> sub) & 1ULL) != 0ULL);
            CHECK(T, got == expected,
                  "iter=%u: preserve mismatch got=%d expected=%d",
                  iter, (int)got, (int)expected);
        }
    }
}

/*
 * Verbatim Battlefield 2 (max settings, build 9cad4bd) ps_2_0 shaders still
 * rejected by native Windows d3d9.dll with D3DERR_INVALIDCALL (0x8876086c)
 * after stripping only oC0_pp.  All 8 failing shaders place def before dcl
 * and set D3DSPDM_PARTIALPRECISION (_pp) on dcl t#, r#, and oC0.
 */
static void test_bf2_ps20_oc0_partial_precision(void)
{
    static const char *T = "bf2_ps20_oc0_partial_precision";
    static const uint32_t bf2_ps_306[] = {
        0xffff0200u, 0x05000051u, 0xa00f0010u, 0x3d800000u, 0x00000000u, 0x00000000u,
        0x00000000u, 0x0200001fu, 0x80000000u, 0xb0230000u, 0x0200001fu, 0x90000000u,
        0xa00f0800u, 0x03000002u, 0x80230000u, 0xb0e40000u, 0xa0e40000u, 0x03000002u,
        0x80230001u, 0xb0e40000u, 0xa0e40001u, 0x03000042u, 0x802f0000u, 0x80e40000u,
        0xa0e40800u, 0x03000042u, 0x802f0001u, 0x80e40001u, 0xa0e40800u, 0x03000002u,
        0x802f0000u, 0x80e40000u, 0x80e40001u, 0x03000002u, 0x80230002u, 0xb0e40000u,
        0xa0e40002u, 0x03000002u, 0x80230001u, 0xb0e40000u, 0xa0e40003u, 0x03000042u,
        0x802f0003u, 0x80e40002u, 0xa0e40800u, 0x03000042u, 0x802f0001u, 0x80e40001u,
        0xa0e40800u, 0x03000002u, 0x802f0000u, 0x80e40000u, 0x80e40003u, 0x03000002u,
        0x802f0000u, 0x80e40001u, 0x80e40000u, 0x03000002u, 0x80230002u, 0xb0e40000u,
        0xa0e40004u, 0x03000002u, 0x80230001u, 0xb0e40000u, 0xa0e40005u, 0x03000042u,
        0x802f0003u, 0x80e40002u, 0xa0e40800u, 0x03000042u, 0x802f0001u, 0x80e40001u,
        0xa0e40800u, 0x03000002u, 0x802f0000u, 0x80e40000u, 0x80e40003u, 0x03000002u,
        0x802f0000u, 0x80e40001u, 0x80e40000u, 0x03000002u, 0x80230002u, 0xb0e40000u,
        0xa0e40006u, 0x03000002u, 0x80230001u, 0xb0e40000u, 0xa0e40007u, 0x03000042u,
        0x802f0003u, 0x80e40002u, 0xa0e40800u, 0x03000042u, 0x802f0001u, 0x80e40001u,
        0xa0e40800u, 0x03000002u, 0x802f0000u, 0x80e40000u, 0x80e40003u, 0x03000002u,
        0x802f0000u, 0x80e40001u, 0x80e40000u, 0x03000002u, 0x80230002u, 0xb0e40000u,
        0xa0e40008u, 0x03000002u, 0x80230001u, 0xb0e40000u, 0xa0e40009u, 0x03000042u,
        0x802f0003u, 0x80e40002u, 0xa0e40800u, 0x03000042u, 0x802f0001u, 0x80e40001u,
        0xa0e40800u, 0x03000002u, 0x802f0000u, 0x80e40000u, 0x80e40003u, 0x03000002u,
        0x802f0000u, 0x80e40001u, 0x80e40000u, 0x03000002u, 0x80230002u, 0xb0e40000u,
        0xa0e4000au, 0x03000002u, 0x80230001u, 0xb0e40000u, 0xa0e4000bu, 0x03000042u,
        0x802f0003u, 0x80e40002u, 0xa0e40800u, 0x03000042u, 0x802f0001u, 0x80e40001u,
        0xa0e40800u, 0x03000002u, 0x802f0000u, 0x80e40000u, 0x80e40003u, 0x03000002u,
        0x802f0000u, 0x80e40001u, 0x80e40000u, 0x03000002u, 0x80230002u, 0xb0e40000u,
        0xa0e4000cu, 0x03000002u, 0x80230001u, 0xb0e40000u, 0xa0e4000du, 0x03000042u,
        0x802f0003u, 0x80e40002u, 0xa0e40800u, 0x03000042u, 0x802f0001u, 0x80e40001u,
        0xa0e40800u, 0x03000002u, 0x802f0000u, 0x80e40000u, 0x80e40003u, 0x03000002u,
        0x802f0000u, 0x80e40001u, 0x80e40000u, 0x03000002u, 0x80230002u, 0xb0e40000u,
        0xa0e4000eu, 0x03000002u, 0x80230001u, 0xb0e40000u, 0xa0e4000fu, 0x03000042u,
        0x802f0003u, 0x80e40002u, 0xa0e40800u, 0x03000042u, 0x802f0001u, 0x80e40001u,
        0xa0e40800u, 0x03000002u, 0x802f0000u, 0x80e40000u, 0x80e40003u, 0x03000002u,
        0x802f0000u, 0x80e40001u, 0x80e40000u, 0x03000005u, 0x802f0000u, 0x80e40000u,
        0xa0000010u, 0x02000001u, 0x802f0800u, 0x80e40000u, 0x0000ffffu,
    };
    static const uint32_t bf2_ps_60[] = {
        0xffff0200u, 0x05000051u, 0xa00f0003u, 0xbf000000u, 0x3f000000u, 0x40800000u,
        0x40000000u, 0x0200001fu, 0x80000000u, 0xb02f0000u, 0x0200001fu, 0x80000000u,
        0xb02f0001u, 0x0200001fu, 0x80000000u, 0xb02f0002u, 0x0200001fu, 0x80000000u,
        0xb02f0006u, 0x0200001fu, 0x80000000u, 0xb0230005u, 0x0200001fu, 0x80000000u,
        0xb02f0003u, 0x0200001fu, 0x80000000u, 0xb0230004u, 0x0200001fu, 0x80000000u,
        0x90030000u, 0x0200001fu, 0x90000000u, 0xa00f0800u, 0x0200001fu, 0x90000000u,
        0xa00f0801u, 0x0200001fu, 0x90000000u, 0xa00f0802u, 0x0200001fu, 0x90000000u,
        0xa00f0803u, 0x0200001fu, 0x90000000u, 0xa00f0804u, 0x0200001fu, 0x90000000u,
        0xa00f0805u, 0x0200001fu, 0x90000000u, 0xa00f0806u, 0x02000001u, 0x80230000u,
        0xb0eb0000u, 0x03000042u, 0x802f0001u, 0xb0e40003u, 0xa0e40805u, 0x03000042u,
        0x802f0000u, 0x80e40000u, 0xa0e40806u, 0x03000005u, 0x80270001u, 0x80e40001u,
        0xb0550002u, 0x04000004u, 0x80270005u, 0x80e40000u, 0xb0000002u, 0x80e40001u,
        0x02000001u, 0x80230001u, 0xb0eb0003u, 0x02000001u, 0x80230000u, 0xb0eb0006u,
        0x03000042u, 0x802f0002u, 0x80e40001u, 0xa0e40806u, 0x03000042u, 0x802f0001u,
        0x80e40000u, 0xa0e40804u, 0x03000042u, 0x802f0000u, 0xb0e40005u, 0xa0e40804u,
        0x03000042u, 0x802f0003u, 0xb0e40006u, 0xa0e40804u, 0x03000005u, 0x80280000u,
        0x80000000u, 0xb0550002u, 0x04000004u, 0x80280000u, 0x80550003u, 0xb0000002u,
        0x80ff0000u, 0x04000004u, 0x80270002u, 0x80e40002u, 0xb0aa0002u, 0x80e40005u,
        0x04000004u, 0x80280000u, 0x80550001u, 0xb0aa0002u, 0x80ff0000u, 0x03000002u,
        0x80280003u, 0x80aa0000u, 0xa0000003u, 0x03000002u, 0x80280002u, 0x80ff0000u,
        0xa0000003u, 0x03000042u, 0x802f0000u, 0xb0e40000u, 0xa0e40800u, 0x03000042u,
        0x802f0001u, 0xb0e40004u, 0xa0e40803u, 0x03000005u, 0x80280000u, 0x80000001u,
        0x90550000u, 0x04000004u, 0x80280001u, 0x80aa0001u, 0x80ff0002u, 0xa0550003u,
        0x04000004u, 0x80280000u, 0x80ff0000u, 0x80ff0003u, 0xa0550003u, 0x03000005u,
        0x80280001u, 0x80ff0001u, 0x80ff0000u, 0x03000005u, 0x80240001u, 0x80ff0001u,
        0xa0aa0003u, 0x03000005u, 0x80270001u, 0x80e40002u, 0x80aa0001u, 0x03000002u,
        0x80270002u, 0x80e40001u, 0x80e40001u, 0x04000004u, 0x80270001u, 0x80ff0001u,
        0xa0aa0003u, 0x81e40002u, 0x04000004u, 0x80270001u, 0xb0ff0002u, 0x80e40001u,
        0x80e40002u, 0x03000005u, 0x80270002u, 0x80e40000u, 0x80e40001u, 0x03000042u,
        0x802f0000u, 0xb0e40004u, 0xa0e40802u, 0x03010042u, 0x802f0001u, 0xb0e40001u,
        0xa0e40801u, 0x03000002u, 0x80280000u, 0x80ff0001u, 0x80ff0001u, 0x04000004u,
        0x80270001u, 0x80ff0000u, 0xa0e40002u, 0x80e40001u, 0x03000005u, 0x80270001u,
        0x80e40002u, 0x80e40001u, 0x02000001u, 0x80280000u, 0xa0ff0003u, 0x04000004u,
        0x80270001u, 0x80ff0000u, 0x80e40001u, 0xa1e40000u, 0x04000004u, 0x80270001u,
        0x90000000u, 0x80e40001u, 0xa0e40000u, 0x03000008u, 0x80280000u, 0xa0e40001u,
        0x80e40000u, 0x03000005u, 0x80270000u, 0x80e40001u, 0x80ff0000u, 0x02000001u,
        0x802f0800u, 0x80e40000u, 0x0000ffffu,
    };
    static const uint32_t bf2_ps_507[] = {
        0xffff0200u, 0x05000051u, 0xa00f0008u, 0x3f800000u, 0xbf800000u, 0x40000000u,
        0x42000000u, 0x05000051u, 0xa00f0009u, 0x3f47ae14u, 0x3f051eb8u, 0x3f266666u,
        0x00000000u, 0x0200001fu, 0x80000000u, 0xb0270000u, 0x0200001fu, 0x80000000u,
        0xb0270001u, 0x0200001fu, 0x80000000u, 0xb0230002u, 0x0200001fu, 0x80000000u,
        0xb0230003u, 0x0200001fu, 0x80000000u, 0xb0230004u, 0x0200001fu, 0x90000000u,
        0xa00f0800u, 0x0200001fu, 0x90000000u, 0xa00f0801u, 0x0200001fu, 0x90000000u,
        0xa00f0802u, 0x0200001fu, 0x90000000u, 0xa00f0803u, 0x03000008u, 0x80280000u,
        0xb0e40000u, 0xb0e40000u, 0x02000007u, 0x80280001u, 0x80ff0000u, 0x03000005u,
        0x80270003u, 0x80ff0001u, 0xb0e40000u, 0x03000042u, 0x802f0000u, 0xb0e40004u,
        0xa0e40803u, 0x02000024u, 0x80270000u, 0xb0e40001u, 0x04000004u, 0x80230001u,
        0x80ff0000u, 0xa0e40007u, 0xa0eb0007u, 0x03000005u, 0x80230002u, 0x80e40000u,
        0xa0e40008u, 0x04000004u, 0x80270006u, 0xb0e40000u, 0x80ff0001u, 0x80e40000u,
        0x04000004u, 0x80030000u, 0x80e40001u, 0x80e40002u, 0xb0e40004u, 0x03000042u,
        0x802f0001u, 0x80e40000u, 0xa0e40801u, 0x03000042u, 0x802f0000u, 0x80e40000u,
        0xa0e40803u, 0x04000004u, 0x80270000u, 0xa0aa0008u, 0x80e40000u, 0xa0550008u,
        0x02000024u, 0x80270004u, 0x80e40000u, 0x03000008u, 0x80380000u, 0x80e40004u,
        0x80e40003u, 0x03000005u, 0x80270003u, 0x80ff0000u, 0xa0e40002u, 0x03000042u,
        0x802f0000u, 0xb0e40002u, 0xa0e40802u, 0x03000042u, 0x802f0002u, 0xb0e40003u,
        0xa0e40800u, 0x03000008u, 0x80280003u, 0x80e40004u, 0xa0e40009u, 0x03000005u,
        0x80270003u, 0x80e40003u, 0x80550002u, 0x03000005u, 0x80280000u, 0x80aa0002u,
        0x80ff0003u, 0x04000004u, 0x80270003u, 0x80ff0000u, 0xa0e40004u, 0x80e40003u,
        0x04000004u, 0x80270003u, 0x80000002u, 0xa0e40006u, 0x80e40003u, 0x03000005u,
        0x80280001u, 0x80ff0001u, 0x80550002u, 0x02000024u, 0x80270005u, 0x80e40006u,
        0x03000005u, 0x80270000u, 0x80e40001u, 0x80e40000u, 0x03000008u, 0x80340001u,
        0x80e40004u, 0x80e40005u, 0x03000005u, 0x80270000u, 0x80e40003u, 0x80e40000u,
        0x03000020u, 0x80280000u, 0x80aa0001u, 0xa0ff0008u, 0x03000002u, 0x80270000u,
        0x80e40000u, 0x80e40000u, 0x03000005u, 0x80280001u, 0x80ff0001u, 0x80ff0000u,
        0x04000004u, 0x80270000u, 0x80ff0001u, 0xa0e40005u, 0x80e40000u, 0x02000001u,
        0x80280000u, 0xa0ff0003u, 0x02000001u, 0x802f0800u, 0x80e40000u, 0x0000ffffu,
    };
    static const uint32_t bf2_ps_3126[] = {
        0xffff0200u, 0x05000051u, 0xa00f000bu, 0x3f800000u, 0xc0000000u, 0x3f4ccccdu,
        0x80000000u, 0x05000051u, 0xa00f000cu, 0x40000000u, 0xbf800000u, 0x3f000000u,
        0xbf000000u, 0x05000051u, 0xa00f000du, 0x3f666666u, 0x00000000u, 0x00000000u,
        0x00000000u, 0x0200001fu, 0x80000000u, 0xb0230000u, 0x0200001fu, 0x80000000u,
        0xb0270001u, 0x0200001fu, 0x80000000u, 0xb0270002u, 0x0200001fu, 0x80000000u,
        0xb02f0004u, 0x0200001fu, 0x80000000u, 0xb02f0003u, 0x0200001fu, 0x80000000u,
        0xb0270005u, 0x0200001fu, 0x80000000u, 0xb0270006u, 0x0200001fu, 0x80000000u,
        0xb0270007u, 0x0200001fu, 0x90000000u, 0xa00f0800u, 0x0200001fu, 0x90000000u,
        0xa00f0801u, 0x0200001fu, 0x90000000u, 0xa00f0802u, 0x0200001fu, 0x90000000u,
        0xa00f0803u, 0x0200001fu, 0x90000000u, 0xa00f0804u, 0x02000001u, 0x80210000u,
        0xa0ff0005u, 0x03000002u, 0x80280000u, 0x80000000u, 0xa0ff000cu, 0x03000002u,
        0x80280000u, 0x81ff0000u, 0xb0550001u, 0x03000002u, 0x80240000u, 0x80ff0000u,
        0xa000000au, 0x02000001u, 0x80280000u, 0xa000000bu, 0x03000002u, 0x80080000u,
        0x80ff0000u, 0xa100000au, 0x03000002u, 0x80080002u, 0x80aa0000u, 0xa055000cu,
        0x03000005u, 0x80080003u, 0x80ff0000u, 0xa055000bu, 0x03000042u, 0x802f0001u,
        0xb0e40000u, 0xa0e40804u, 0x04000004u, 0x80270000u, 0xa000000cu, 0x80e40001u,
        0xa055000cu, 0x0300000bu, 0x80080000u, 0x80ff0002u, 0x80ff0003u, 0x02000024u,
        0x80270004u, 0x80e40000u, 0x0300000au, 0x80240001u, 0x80ff0000u, 0xa0aa000bu,
        0x03000008u, 0x80280000u, 0xb0e40006u, 0x80e40004u, 0x03000002u, 0x80280000u,
        0x80aa0001u, 0x80ff0000u, 0x04000004u, 0x80240001u, 0x80ff0000u, 0xa0aa000cu,
        0xa0aa000cu, 0x02000001u, 0x80020000u, 0xa0aa000cu, 0x04000004u, 0x80230000u,
        0xa0aa0006u, 0x80550000u, 0xb0e80001u, 0x03000008u, 0x80210001u, 0xb0e40005u,
        0x80e40004u, 0x03000008u, 0x80220001u, 0xb0e40007u, 0x80e40004u, 0x0300000bu,
        0x80280000u, 0x80aa0001u, 0xa0ff000bu, 0x03000002u, 0x80230000u, 0x80e40000u,
        0x80e40001u, 0x03000002u, 0x80230000u, 0x80e40000u, 0xa1e40006u, 0x02000006u,
        0x80240001u, 0xa0aa0006u, 0x03000005u, 0x80210000u, 0x80000000u, 0x80aa0001u,
        0x04000004u, 0x80220000u, 0x80550000u, 0x81aa0001u, 0xa000000bu, 0x0300000au,
        0x80280005u, 0x80ff0000u, 0xa000000du, 0x02000001u, 0x802b0003u, 0xb0e40004u,
        0x02000001u, 0x80240003u, 0xb0ff0003u, 0x03000042u, 0x802f0002u, 0x80e40000u,
        0xa0e40802u, 0x03000042u, 0x802f0000u, 0xb0e40000u, 0xa0e40803u, 0x04000012u,
        0x80270001u, 0x80ff0005u, 0xa0e40009u, 0x80e40002u, 0x03010042u, 0x802f0002u,
        0xb0e40004u, 0xa0e40800u, 0x03010042u, 0x802f0003u, 0x80e40003u, 0xa0e40801u,
        0x02000024u, 0x80270005u, 0xb0e40003u, 0x03000008u, 0x80380003u, 0x80e40005u,
        0x80e40004u, 0x03000005u, 0x80240002u, 0x80000002u, 0x80000003u, 0x03000020u,
        0x80280002u, 0x80ff0003u, 0xa0000008u, 0x03000008u, 0x80380003u, 0xb0e40002u,
        0x80e40004u, 0x03000005u, 0x80280001u, 0x80ff0001u, 0x80ff0002u, 0x03000005u,
        0x80280002u, 0x80aa0002u, 0x80ff0003u, 0x03000005u, 0x80280001u, 0x80aa0002u,
        0x80ff0001u, 0x04000004u, 0x80270001u, 0x80ff0002u, 0xa0e40002u, 0x80e40001u,
        0x03000005u, 0x80070002u, 0x80ff0001u, 0xa0e40003u, 0x04000004u, 0x80270000u,
        0x80e40001u, 0x80e40000u, 0x80e40002u, 0x03000005u, 0x80280000u, 0x80ff0000u,
        0xa0ff0007u, 0x02000001u, 0x802f0800u, 0x80e40000u, 0x0000ffffu,
    };
    static const struct {
        const char *name;
        const uint32_t *code;
        uint32_t dwords;
        uint32_t expected_ver;
    } cases[] = {
        { "shid=306", bf2_ps_306, (uint32_t)(sizeof(bf2_ps_306) / 4u),
          0xffff0200u },
        { "shid=60", bf2_ps_60, (uint32_t)(sizeof(bf2_ps_60) / 4u),
          0xffff0201u },
        { "shid=507", bf2_ps_507, (uint32_t)(sizeof(bf2_ps_507) / 4u),
          0xffff0201u },
        { "shid=3126", bf2_ps_3126, (uint32_t)(sizeof(bf2_ps_3126) / 4u),
          0xffff0201u },
    };
    uint32_t i;

    for (i = 0; i < (uint32_t)(sizeof(cases) / sizeof(cases[0])); i++) {
        uint32_t out[512];
        uint32_t out2[512];
        uint32_t out_dwords = 0;
        uint32_t out2_dwords = 0;
        uint32_t pos;
        uint32_t dcl_count = 0;
        uint32_t def_count = 0;
        bool saw_def = false;
        bool saw_exec = false;
        bool changed;

        changed = vmsvga3d_d3d9_normalize_legacy_shader_bytecode(
            VMSVGA3D_D3D9_SHADER_STAGE_PIXEL, cases[i].code, cases[i].dwords,
            NULL, 0, out, (uint32_t)(sizeof(out) / 4u), &out_dwords);
        CHECK(T, changed, "%s expected normalization change", cases[i].name);
        CHECK(T, out_dwords == cases[i].dwords,
              "%s dwords mismatch got=%u expected=%u",
              cases[i].name, out_dwords, cases[i].dwords);
        CHECK(T, out[0] == cases[i].expected_ver &&
              out[out_dwords - 1u] == 0x0000ffffu,
              "%s version/end token mismatch got=0x%08x expected=0x%08x",
              cases[i].name, out[0], cases[i].expected_ver);

        pos = 1u;
        while (pos < out_dwords) {
            uint32_t inst = out[pos];
            uint32_t op = inst & 0xFFFFu;
            uint32_t sz = (inst >> 24) & 0xFu;

            if (op == D3D9_SHADER_OP_END) {
                CHECK(T, pos == out_dwords - 1u,
                      "%s premature end at %u", cases[i].name, pos);
                break;
            }
            if (op == D3D9_SHADER_OP_DCL) {
                CHECK(T, !saw_def && !saw_exec,
                      "%s dcl at %u out of order (def=%d exec=%d)",
                      cases[i].name, pos, (int)saw_def, (int)saw_exec);
                CHECK(T, (out[pos + 2u] & D3D9_SHADER_DSTMOD_PARTIALPRECISION) == 0u,
                      "%s dcl at %u retained _pp (0x%08x)",
                      cases[i].name, pos, out[pos + 2u]);
                dcl_count++;
            } else if (op == D3D9_SHADER_OP_DEF ||
                       op == D3D9_SHADER_OP_DEFI ||
                       op == D3D9_SHADER_OP_DEFB) {
                CHECK(T, !saw_exec, "%s def at %u after exec",
                      cases[i].name, pos);
                saw_def = true;
                def_count++;
            } else {
                saw_exec = true;
                CHECK(T, (out[pos + 1u] & D3D9_SHADER_DSTMOD_PARTIALPRECISION) == 0u,
                      "%s op 0x%x at %u retained _pp (0x%08x)",
                      cases[i].name, op, pos, out[pos + 1u]);
            }
            pos += 1u + sz;
        }
        CHECK(T, dcl_count > 0u && def_count > 0u,
              "%s lost dcl/def (%u/%u)", cases[i].name, dcl_count, def_count);

        /* Idempotency: normalized shader must not change on second pass. */
        changed = vmsvga3d_d3d9_normalize_legacy_shader_bytecode(
            VMSVGA3D_D3D9_SHADER_STAGE_PIXEL, out, out_dwords,
            NULL, 0, out2, (uint32_t)(sizeof(out2) / 4u), &out2_dwords);
        CHECK(T, !changed, "%s expected second pass to be a no-op",
              cases[i].name);
    }

    /* Edge cases: preserve _sat, keep clean dcl-then-def + comment untouched,
     * ignore ps_1_4. */
    {
        static const uint32_t ps20_clean_comment[] = {
            0xffff0200u,
            0x0001fffeu, 0x12345678u,
            0x0200001fu, 0x80000000u, 0xb0030000u,
            0x0200001fu, 0x90000000u, 0xa00f0800u,
            0x05000051u, 0xa00f0000u, 0x3f800000u, 0u, 0u, 0u,
            0x02000001u, 0x800f0800u, 0x80e40000u,
            0x0000ffffu
        };
        static const uint32_t ps20_oc0_sat[] = {
            0xffff0200u, 0x02000001u, 0x801f0800u, 0x80e40000u, 0x0000ffffu
        };
        static const uint32_t ps20_oc0_sat_pp[] = {
            0xffff0200u, 0x02000001u, 0x803f0800u, 0x80e40000u, 0x0000ffffu
        };
        static const uint32_t ps20_oc1_pp[] = {
            0xffff0200u, 0x02000001u, 0x802f0801u, 0x80e40000u, 0x0000ffffu
        };
        static const uint32_t ps20_r0_sat_pp[] = {
            0xffff0200u, 0x02000001u, 0x803f0000u, 0x80e40001u,
            0x02000001u, 0x800f0800u, 0x80e40000u, 0x0000ffffu
        };
        static const uint32_t ps14_oc0_pp[] = {
            0xffff0104u, 0x00000001u, 0x802f0800u, 0x80e40000u, 0x0000ffffu
        };
        uint32_t out[32];
        uint32_t out_dwords = 0;

        CHECK(T, !vmsvga3d_d3d9_normalize_legacy_shader_bytecode(
            VMSVGA3D_D3D9_SHADER_STAGE_PIXEL, ps20_clean_comment,
            (uint32_t)(sizeof(ps20_clean_comment) / 4u),
            NULL, 0, out, 32u, &out_dwords),
            "clean dcl-before-def with comment should not change");
        CHECK(T, !vmsvga3d_d3d9_normalize_legacy_shader_bytecode(
            VMSVGA3D_D3D9_SHADER_STAGE_PIXEL, ps20_oc0_sat, 5u,
            NULL, 0, out, 32u, &out_dwords),
            "oC0_sat must not be stripped");
        CHECK(T, vmsvga3d_d3d9_normalize_legacy_shader_bytecode(
            VMSVGA3D_D3D9_SHADER_STAGE_PIXEL, ps20_oc0_sat_pp, 5u,
            NULL, 0, out, 32u, &out_dwords) &&
            out_dwords == 5u && out[2] == 0x801f0800u,
            "oC0_sat_pp should strip only _pp (got 0x%08x)", out[2]);
        CHECK(T, vmsvga3d_d3d9_normalize_legacy_shader_bytecode(
            VMSVGA3D_D3D9_SHADER_STAGE_PIXEL, ps20_oc1_pp, 5u,
            NULL, 0, out, 32u, &out_dwords) &&
            out_dwords == 5u && out[2] == 0x800f0801u,
            "oC1_pp should strip _pp (got 0x%08x)", out[2]);
        CHECK(T, vmsvga3d_d3d9_normalize_legacy_shader_bytecode(
            VMSVGA3D_D3D9_SHADER_STAGE_PIXEL, ps20_r0_sat_pp, 8u,
            NULL, 0, out, 32u, &out_dwords) &&
            out_dwords == 8u && out[2] == 0x801f0000u,
            "r0_sat_pp should strip only _pp (got 0x%08x)", out[2]);
        static const uint32_t ps20_arb_swz[] = {
            0xffff0200u,
            0x0200001fu, 0x80000000u, 0xb00f0000u,
            0x02000001u, 0x800f0800u, 0xb0eb0000u,
            0x0000ffffu
        };
        static const uint32_t ps20_rep_swz[] = {
            0xffff0200u,
            0x0200001fu, 0x80000000u, 0xb00f0000u,
            0x02000001u, 0x800f0800u, 0xb0000000u,
            0x0000ffffu
        };
        static const uint32_t ps2b_arb_swz[] = {
            0xffff0202u,
            0x0200001fu, 0x80000000u, 0xb00f0000u,
            0x02000001u, 0x800f0800u, 0xb0eb0000u,
            0x0000ffffu
        };

        CHECK(T, !vmsvga3d_d3d9_normalize_legacy_shader_bytecode(
            VMSVGA3D_D3D9_SHADER_STAGE_PIXEL, ps14_oc0_pp, 5u,
            NULL, 0, out, 32u, &out_dwords),
            "ps_1_4 oC0_pp must remain untouched");
        CHECK(T, vmsvga3d_d3d9_normalize_legacy_shader_bytecode(
            VMSVGA3D_D3D9_SHADER_STAGE_PIXEL, ps20_arb_swz, 8u,
            NULL, 0, out, 32u, &out_dwords) &&
            out_dwords == 8u && out[0] == 0xffff0201u &&
            out[6] == 0xb0eb0000u,
            "ps_2_0 arbitrary swizzle should upgrade to ps_2_a (got 0x%08x)",
            out[0]);
        CHECK(T, !vmsvga3d_d3d9_normalize_legacy_shader_bytecode(
            VMSVGA3D_D3D9_SHADER_STAGE_PIXEL, ps20_rep_swz, 8u,
            NULL, 0, out, 32u, &out_dwords),
            "ps_2_0 replicate swizzle must stay ps_2_0");
        CHECK(T, !vmsvga3d_d3d9_normalize_legacy_shader_bytecode(
            VMSVGA3D_D3D9_SHADER_STAGE_PIXEL, ps2b_arb_swz, 8u,
            NULL, 0, out, 32u, &out_dwords),
            "ps_2_b shader must not be downgraded to ps_2_a");
    }
}

int main(int argc, char **argv)
{
    int i;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--seed") == 0 && i + 1 < argc) {
            g_seed = strtoull(argv[++i], NULL, 0);
        }
    }

    test_pes3_captured_shaders_and_layouts();
    test_matrix_op_writemask_variants();
    test_matrix_op_dst_src0_alias();
    test_ubyte4_offset_edge_cases_and_safety();
    test_randomized_vgpu9_stress();
    test_diag_texture_mip0_stats();
    test_diag_vertex_sampling();
    test_d3d9_gb_invalidate_mob_coherence();
    test_cubemap_volume_dirty_mark_and_implicit_volume();
    test_d3d9_gb_update_preserve_policy();
    test_bf2_ps20_oc0_partial_precision();

    if (g_failures != 0u) {
        fprintf(stderr, "test_vmsvga_vgpu9_legacy: %u failure(s) (seed=0x%"
                PRIx64 ")\n", g_failures, g_seed);
        return 1;
    }

    printf("test_vmsvga_vgpu9_legacy: ALL PASSED (seed=0x%" PRIx64 ")\n",
           g_seed);
    return 0;
}
