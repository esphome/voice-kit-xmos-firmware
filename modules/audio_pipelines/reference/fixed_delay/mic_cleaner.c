#include <string.h>

#include "mic_cleaner.h"

/* Only tile 1 runs it. A build for the host has no tile. */
#if !defined(THIS_XCORE_TILE) || (THIS_XCORE_TILE == 1)

#define SAMPLE_RATE         (16000.0f)
/* Time constant of the statistics */
#define MEMORY_S            (0.5f)
/* Level of white noise, in dB relative to full scale, below which the room sound stays */
#define FLOOR_DB            (-90.0f)
/* Diagonal loading relative to the mean power of the taps */
#define LOADING             (1e-3f)

/* Square root of a Hann window: applied before the FFT and after the inverse FFT, the
 * windows of two steps add up to 1. window_half[n] = sin(pi n / WINDOW), n = 0..HOP.
 * The values are those of sinf() of the xcore tools, as bit-exact hexadecimal constants. */
static const float window_half[MIC_CLEANER_HOP + 1] = {
    0x0.0p+0f, 0x1.acee6e0000000p-9f, 0x1.acedd80000000p-8f, 0x1.41b1a60000000p-7f, 0x1.aceb7e0000000p-7f, 0x1.0c12140000000p-6f,
    0x1.41adae0000000p-6f, 0x1.7748640000000p-6f, 0x1.ace2160000000p-6f, 0x1.e27a980000000p-6f, 0x1.0c08e40000000p-5f, 0x1.26d3c00000000p-5f,
    0x1.419dce0000000p-5f, 0x1.5c66fa0000000p-5f, 0x1.772f300000000p-5f, 0x1.91f6600000000p-5f, 0x1.acbc760000000p-5f, 0x1.c7815e0000000p-5f,
    0x1.e245060000000p-5f, 0x1.fd075e0000000p-5f, 0x1.0be4280000000p-4f, 0x1.1943e40000000p-4f, 0x1.26a2dc0000000p-4f, 0x1.3401020000000p-4f,
    0x1.415e540000000p-4f, 0x1.4ebac20000000p-4f, 0x1.5c16460000000p-4f, 0x1.6970d60000000p-4f, 0x1.76ca680000000p-4f, 0x1.8422f20000000p-4f,
    0x1.917a6c0000000p-4f, 0x1.9ed0cc0000000p-4f, 0x1.ac260a0000000p-4f, 0x1.b97a1c0000000p-4f, 0x1.c6ccf60000000p-4f, 0x1.d41e940000000p-4f,
    0x1.e16ee60000000p-4f, 0x1.eebde60000000p-4f, 0x1.fc0b8e0000000p-4f, 0x1.04abe80000000p-3f, 0x1.0b51520000000p-3f, 0x1.11f6000000000p-3f,
    0x1.1899ee0000000p-3f, 0x1.1f3d180000000p-3f, 0x1.25df760000000p-3f, 0x1.2c81060000000p-3f, 0x1.3321c40000000p-3f, 0x1.39c1ac0000000p-3f,
    0x1.4060b80000000p-3f, 0x1.46fee20000000p-3f, 0x1.4d9c240000000p-3f, 0x1.5438800000000p-3f, 0x1.5ad3ea0000000p-3f, 0x1.616e620000000p-3f,
    0x1.6807e20000000p-3f, 0x1.6ea0660000000p-3f, 0x1.7537e60000000p-3f, 0x1.7bce620000000p-3f, 0x1.8263d40000000p-3f, 0x1.88f8360000000p-3f,
    0x1.8f8b840000000p-3f, 0x1.961dbc0000000p-3f, 0x1.9caed20000000p-3f, 0x1.a33ecc0000000p-3f, 0x1.a9cd9c0000000p-3f, 0x1.b05b420000000p-3f,
    0x1.b6e7ba0000000p-3f, 0x1.bd72fa0000000p-3f, 0x1.c3fd060000000p-3f, 0x1.ca85d20000000p-3f, 0x1.d10d5e0000000p-3f, 0x1.d793a20000000p-3f,
    0x1.de189c0000000p-3f, 0x1.e49c440000000p-3f, 0x1.eb1e9a0000000p-3f, 0x1.f19f9a0000000p-3f, 0x1.f81f380000000p-3f, 0x1.fe9d760000000p-3f,
    0x1.028d280000000p-2f, 0x1.05cade0000000p-2f, 0x1.0907dc0000000p-2f, 0x1.0c44220000000p-2f, 0x1.0f7faa0000000p-2f, 0x1.12ba740000000p-2f,
    0x1.15f47e0000000p-2f, 0x1.192dc20000000p-2f, 0x1.1c66440000000p-2f, 0x1.1f9dfe0000000p-2f, 0x1.22d4ec0000000p-2f, 0x1.260b0e0000000p-2f,
    0x1.2940620000000p-2f, 0x1.2c74e80000000p-2f, 0x1.2fa8980000000p-2f, 0x1.32db740000000p-2f, 0x1.360d7a0000000p-2f, 0x1.393ea60000000p-2f,
    0x1.3c6ef40000000p-2f, 0x1.3f9e660000000p-2f, 0x1.42ccf80000000p-2f, 0x1.45faa20000000p-2f, 0x1.49276c0000000p-2f, 0x1.4c53500000000p-2f,
    0x1.4f7e4a0000000p-2f, 0x1.52a8560000000p-2f, 0x1.55d1780000000p-2f, 0x1.58f9a80000000p-2f, 0x1.5c20e60000000p-2f, 0x1.5f47300000000p-2f,
    0x1.626c840000000p-2f, 0x1.6590de0000000p-2f, 0x1.68b43e0000000p-2f, 0x1.6bd69e0000000p-2f, 0x1.6ef8020000000p-2f, 0x1.7218620000000p-2f,
    0x1.7537c20000000p-2f, 0x1.78561a0000000p-2f, 0x1.7b73680000000p-2f, 0x1.7e8fae0000000p-2f, 0x1.81aae80000000p-2f, 0x1.84c5120000000p-2f,
    0x1.87de2c0000000p-2f, 0x1.8af6320000000p-2f, 0x1.8e0d240000000p-2f, 0x1.9122fa0000000p-2f, 0x1.9437bc0000000p-2f, 0x1.974b600000000p-2f,
    0x1.9a5de80000000p-2f, 0x1.9d6f4e0000000p-2f, 0x1.a07f920000000p-2f, 0x1.a38eb40000000p-2f, 0x1.a69cac0000000p-2f, 0x1.a9a97e0000000p-2f,
    0x1.acb5240000000p-2f, 0x1.afbfa00000000p-2f, 0x1.b2c8e60000000p-2f, 0x1.b5d1000000000p-2f, 0x1.b8d7e80000000p-2f, 0x1.bbdd960000000p-2f,
    0x1.bee2100000000p-2f, 0x1.c1e5500000000p-2f, 0x1.c4e7560000000p-2f, 0x1.c7e81a0000000p-2f, 0x1.cae7a00000000p-2f, 0x1.cde5e40000000p-2f,
    0x1.d0e2e40000000p-2f, 0x1.d3de9e0000000p-2f, 0x1.d6d90e0000000p-2f, 0x1.d9d2340000000p-2f, 0x1.dcca0e0000000p-2f, 0x1.dfc09a0000000p-2f,
    0x1.e2b5d40000000p-2f, 0x1.e5a9bc0000000p-2f, 0x1.e89c500000000p-2f, 0x1.eb8d8c0000000p-2f, 0x1.ee7d6e0000000p-2f, 0x1.f16bf40000000p-2f,
    0x1.f459220000000p-2f, 0x1.f744ec0000000p-2f, 0x1.fa2f560000000p-2f, 0x1.fd18600000000p-2f, 0x1.0000000000000p-1f, 0x1.01731e0000000p-1f,
    0x1.02e5880000000p-1f, 0x1.0457380000000p-1f, 0x1.05c8360000000p-1f, 0x1.0738780000000p-1f, 0x1.08a8060000000p-1f, 0x1.0a16d80000000p-1f,
    0x1.0b84f00000000p-1f, 0x1.0cf24a0000000p-1f, 0x1.0e5ee80000000p-1f, 0x1.0fcaca0000000p-1f, 0x1.1135ec0000000p-1f, 0x1.12a04e0000000p-1f,
    0x1.1409f20000000p-1f, 0x1.1572d20000000p-1f, 0x1.16daee0000000p-1f, 0x1.1842480000000p-1f, 0x1.19a8dc0000000p-1f, 0x1.1b0eac0000000p-1f,
    0x1.1c73b40000000p-1f, 0x1.1dd7f60000000p-1f, 0x1.1f3b6e0000000p-1f, 0x1.209e1e0000000p-1f, 0x1.2200000000000p-1f, 0x1.2361180000000p-1f,
    0x1.24c1640000000p-1f, 0x1.2620e20000000p-1f, 0x1.277f940000000p-1f, 0x1.28dd740000000p-1f, 0x1.2a3a860000000p-1f, 0x1.2b96c20000000p-1f,
    0x1.2cf2300000000p-1f, 0x1.2e4cca0000000p-1f, 0x1.2fa6900000000p-1f, 0x1.30ff800000000p-1f, 0x1.32579c0000000p-1f, 0x1.33aede0000000p-1f,
    0x1.3505480000000p-1f, 0x1.365adc0000000p-1f, 0x1.37af940000000p-1f, 0x1.3903720000000p-1f, 0x1.3a56740000000p-1f, 0x1.3ba89c0000000p-1f,
    0x1.3cf9e20000000p-1f, 0x1.3e4a4c0000000p-1f, 0x1.3f99d60000000p-1f, 0x1.40e8800000000p-1f, 0x1.4236480000000p-1f, 0x1.4383300000000p-1f,
    0x1.44cf340000000p-1f, 0x1.461a520000000p-1f, 0x1.47648c0000000p-1f, 0x1.48ade20000000p-1f, 0x1.49f6500000000p-1f, 0x1.4b3dd60000000p-1f,
    0x1.4c84760000000p-1f, 0x1.4dca2a0000000p-1f, 0x1.4f0ef40000000p-1f, 0x1.5052d20000000p-1f, 0x1.5195c80000000p-1f, 0x1.52d7ce0000000p-1f,
    0x1.5418e60000000p-1f, 0x1.5559100000000p-1f, 0x1.56984a0000000p-1f, 0x1.57d6940000000p-1f, 0x1.5913ec0000000p-1f, 0x1.5a50520000000p-1f,
    0x1.5b8bc60000000p-1f, 0x1.5cc6460000000p-1f, 0x1.5dffd00000000p-1f, 0x1.5f38660000000p-1f, 0x1.6070020000000p-1f, 0x1.61a6a80000000p-1f,
    0x1.62dc580000000p-1f, 0x1.64110e0000000p-1f, 0x1.6544cc0000000p-1f, 0x1.66778c0000000p-1f, 0x1.67a9520000000p-1f, 0x1.68da1a0000000p-1f,
    0x1.6a09e80000000p-1f, 0x1.6b38b40000000p-1f, 0x1.6c66840000000p-1f, 0x1.6d93540000000p-1f, 0x1.6ebf220000000p-1f, 0x1.6fe9f00000000p-1f,
    0x1.7113b80000000p-1f, 0x1.723c800000000p-1f, 0x1.7364440000000p-1f, 0x1.748b060000000p-1f, 0x1.75b0c00000000p-1f, 0x1.76d5740000000p-1f,
    0x1.77f9200000000p-1f, 0x1.791bc40000000p-1f, 0x1.7a3d600000000p-1f, 0x1.7b5df40000000p-1f, 0x1.7c7d7c0000000p-1f, 0x1.7d9bf80000000p-1f,
    0x1.7eb9680000000p-1f, 0x1.7fd5ce0000000p-1f, 0x1.80f1260000000p-1f, 0x1.820b700000000p-1f, 0x1.8324aa0000000p-1f, 0x1.843cd60000000p-1f,
    0x1.8553f00000000p-1f, 0x1.8669f80000000p-1f, 0x1.877ef00000000p-1f, 0x1.8892d20000000p-1f, 0x1.89a5a20000000p-1f, 0x1.8ab75e0000000p-1f,
    0x1.8bc8060000000p-1f, 0x1.8cd7980000000p-1f, 0x1.8de6140000000p-1f, 0x1.8ef3780000000p-1f, 0x1.8fffc40000000p-1f, 0x1.910af80000000p-1f,
    0x1.9215100000000p-1f, 0x1.931e100000000p-1f, 0x1.9425f40000000p-1f, 0x1.952cbe0000000p-1f, 0x1.96326a0000000p-1f, 0x1.9736f80000000p-1f,
    0x1.983a6a0000000p-1f, 0x1.993cbc0000000p-1f, 0x1.9a3df20000000p-1f, 0x1.9b3e060000000p-1f, 0x1.9c3cfa0000000p-1f, 0x1.9d3acc0000000p-1f,
    0x1.9e377a0000000p-1f, 0x1.9f33080000000p-1f, 0x1.a02d720000000p-1f, 0x1.a126b80000000p-1f, 0x1.a21ed60000000p-1f, 0x1.a315d40000000p-1f,
    0x1.a40ba80000000p-1f, 0x1.a500580000000p-1f, 0x1.a5f3de0000000p-1f, 0x1.a6e63e0000000p-1f, 0x1.a7d7740000000p-1f, 0x1.a8c7820000000p-1f,
    0x1.a9b6620000000p-1f, 0x1.aaa41a0000000p-1f, 0x1.ab90a80000000p-1f, 0x1.ac7c060000000p-1f, 0x1.ad663a0000000p-1f, 0x1.ae4f400000000p-1f,
    0x1.af371a0000000p-1f, 0x1.b01dc40000000p-1f, 0x1.b1033e0000000p-1f, 0x1.b1e7880000000p-1f, 0x1.b2caa00000000p-1f, 0x1.b3ac8a0000000p-1f,
    0x1.b48d400000000p-1f, 0x1.b56cc60000000p-1f, 0x1.b64b180000000p-1f, 0x1.b728320000000p-1f, 0x1.b8041e0000000p-1f, 0x1.b8ded20000000p-1f,
    0x1.b9b8520000000p-1f, 0x1.ba909c0000000p-1f, 0x1.bb67b00000000p-1f, 0x1.bc3d8c0000000p-1f, 0x1.bd122e0000000p-1f, 0x1.bde59a0000000p-1f,
    0x1.beb7cc0000000p-1f, 0x1.bf88c60000000p-1f, 0x1.c058820000000p-1f, 0x1.c127060000000p-1f, 0x1.c1f4500000000p-1f, 0x1.c2c05e0000000p-1f,
    0x1.c38b300000000p-1f, 0x1.c454c40000000p-1f, 0x1.c51d1a0000000p-1f, 0x1.c5e4340000000p-1f, 0x1.c6aa0c0000000p-1f, 0x1.c76ea80000000p-1f,
    0x1.c832020000000p-1f, 0x1.c8f41e0000000p-1f, 0x1.c9b4f80000000p-1f, 0x1.ca74920000000p-1f, 0x1.cb32e80000000p-1f, 0x1.cbeffc0000000p-1f,
    0x1.ccabd00000000p-1f, 0x1.cd665e0000000p-1f, 0x1.ce1faa0000000p-1f, 0x1.ced7ae0000000p-1f, 0x1.cf8e720000000p-1f, 0x1.d043ee0000000p-1f,
    0x1.d0f8260000000p-1f, 0x1.d1ab160000000p-1f, 0x1.d25cc00000000p-1f, 0x1.d30d220000000p-1f, 0x1.d3bc3c0000000p-1f, 0x1.d46a0e0000000p-1f,
    0x1.d516980000000p-1f, 0x1.d5c1d80000000p-1f, 0x1.d66bcc0000000p-1f, 0x1.d7147a0000000p-1f, 0x1.d7bbdc0000000p-1f, 0x1.d861f20000000p-1f,
    0x1.d906be0000000p-1f, 0x1.d9aa3e0000000p-1f, 0x1.da4c700000000p-1f, 0x1.daed540000000p-1f, 0x1.db8cee0000000p-1f, 0x1.dc2b380000000p-1f,
    0x1.dcc8360000000p-1f, 0x1.dd63e00000000p-1f, 0x1.ddfe400000000p-1f, 0x1.de97500000000p-1f, 0x1.df2f100000000p-1f, 0x1.dfc5800000000p-1f,
    0x1.e05a9e0000000p-1f, 0x1.e0ee6c0000000p-1f, 0x1.e180e60000000p-1f, 0x1.e212100000000p-1f, 0x1.e2a1e80000000p-1f, 0x1.e3306e0000000p-1f,
    0x1.e3bda00000000p-1f, 0x1.e4497e0000000p-1f, 0x1.e4d4080000000p-1f, 0x1.e55d3c0000000p-1f, 0x1.e5e51e0000000p-1f, 0x1.e66baa0000000p-1f,
    0x1.e6f0e20000000p-1f, 0x1.e774c20000000p-1f, 0x1.e7f74e0000000p-1f, 0x1.e878820000000p-1f, 0x1.e8f8600000000p-1f, 0x1.e976e60000000p-1f,
    0x1.e9f4160000000p-1f, 0x1.ea6fee0000000p-1f, 0x1.eaea6c0000000p-1f, 0x1.eb63920000000p-1f, 0x1.ebdb600000000p-1f, 0x1.ec51d40000000p-1f,
    0x1.ecc6ee0000000p-1f, 0x1.ed3ab00000000p-1f, 0x1.edad160000000p-1f, 0x1.ee1e240000000p-1f, 0x1.ee8dd40000000p-1f, 0x1.eefc2c0000000p-1f,
    0x1.ef69260000000p-1f, 0x1.efd4c60000000p-1f, 0x1.f03f080000000p-1f, 0x1.f0a7f00000000p-1f, 0x1.f10f7c0000000p-1f, 0x1.f175a80000000p-1f,
    0x1.f1da780000000p-1f, 0x1.f23dec0000000p-1f, 0x1.f2a0020000000p-1f, 0x1.f300b80000000p-1f, 0x1.f360120000000p-1f, 0x1.f3be0c0000000p-1f,
    0x1.f41aa80000000p-1f, 0x1.f475e60000000p-1f, 0x1.f4cfc40000000p-1f, 0x1.f528420000000p-1f, 0x1.f57f600000000p-1f, 0x1.f5d51e0000000p-1f,
    0x1.f6297e0000000p-1f, 0x1.f67c7c0000000p-1f, 0x1.f6ce180000000p-1f, 0x1.f71e540000000p-1f, 0x1.f76d300000000p-1f, 0x1.f7baaa0000000p-1f,
    0x1.f806c20000000p-1f, 0x1.f8517a0000000p-1f, 0x1.f89ace0000000p-1f, 0x1.f8e2c00000000p-1f, 0x1.f929500000000p-1f, 0x1.f96e7e0000000p-1f,
    0x1.f9b24a0000000p-1f, 0x1.f9f4b20000000p-1f, 0x1.fa35b60000000p-1f, 0x1.fa75580000000p-1f, 0x1.fab3960000000p-1f, 0x1.faf0700000000p-1f,
    0x1.fb2be80000000p-1f, 0x1.fb65fa0000000p-1f, 0x1.fb9eaa0000000p-1f, 0x1.fbd5f40000000p-1f, 0x1.fc0bda0000000p-1f, 0x1.fc405c0000000p-1f,
    0x1.fc73780000000p-1f, 0x1.fca5300000000p-1f, 0x1.fcd5840000000p-1f, 0x1.fd04720000000p-1f, 0x1.fd31fa0000000p-1f, 0x1.fd5e1c0000000p-1f,
    0x1.fd88da0000000p-1f, 0x1.fdb2320000000p-1f, 0x1.fdda240000000p-1f, 0x1.fe00b20000000p-1f, 0x1.fe25d80000000p-1f, 0x1.fe49980000000p-1f,
    0x1.fe6bf20000000p-1f, 0x1.fe8ce80000000p-1f, 0x1.feac760000000p-1f, 0x1.feca9c0000000p-1f, 0x1.fee75e0000000p-1f, 0x1.ff02b80000000p-1f,
    0x1.ff1cac0000000p-1f, 0x1.ff35380000000p-1f, 0x1.ff4c5e0000000p-1f, 0x1.ff621e0000000p-1f, 0x1.ff76760000000p-1f, 0x1.ff89680000000p-1f,
    0x1.ff9af20000000p-1f, 0x1.ffab160000000p-1f, 0x1.ffb9d20000000p-1f, 0x1.ffc7280000000p-1f, 0x1.ffd3160000000p-1f, 0x1.ffdd9c0000000p-1f,
    0x1.ffe6bc0000000p-1f, 0x1.ffee740000000p-1f, 0x1.fff4c60000000p-1f, 0x1.fff9b00000000p-1f, 0x1.fffd320000000p-1f, 0x1.ffff4c0000000p-1f,
    0x1.0000000000000p+0f,
};
/* exp(-HOP / (MEMORY_S * SAMPLE_RATE)) */
#define FORGET              (0x1.e22ef60000000p-1f)
/* 10^(FLOOR_DB / 10) * (WINDOW / 2) / (1 - FORGET): what the statistics of a band hold for
 * white noise at the floor level */
#define FLOOR               (0x1.1491ac0000000p-17f)

static inline float window(unsigned n)
{
    return n <= MIC_CLEANER_HOP ? window_half[n] : window_half[MIC_CLEANER_WINDOW - n];
}

void mic_cleaner_init(mic_cleaner_state_t *state)
{
    memset(state, 0, sizeof(*state));
    state->next_solve = 1;
    state->forget = FORGET;
    state->floor = FLOOR;
}

/* Solve (R + load I) w = p for one band. R is Hermitian and positive, so L D L^H works
 * without a pivot. */
static void solve_band(mic_cleaner_state_t *state, unsigned k)
{
    const float *diag = state->corr_diag[k];
    const complex_float_t *off = state->corr_off[k];
    const complex_float_t *p = state->cross[k];
    const float load = LOADING * (diag[0] + diag[1] + diag[2]) / MIC_CLEANER_TAPS + state->floor;

    /* Lower triangle: a10 = conj(r01), a20 = conj(r02), a21 = conj(r12) */
    const float d0 = diag[0] + load;
    const float l10_re = off[0].re / d0, l10_im = -off[0].im / d0;
    const float l20_re = off[1].re / d0, l20_im = -off[1].im / d0;
    const float d1 = diag[1] + load - (l10_re * l10_re + l10_im * l10_im) * d0;
    /* a21 - l20 conj(l10) d0 */
    const float t_re = off[2].re - (l20_re * l10_re + l20_im * l10_im) * d0;
    const float t_im = -off[2].im - (l20_im * l10_re - l20_re * l10_im) * d0;
    const float l21_re = t_re / d1, l21_im = t_im / d1;
    const float d2 = diag[2] + load - (l20_re * l20_re + l20_im * l20_im) * d0
                     - (l21_re * l21_re + l21_im * l21_im) * d1;

    /* L y = p */
    const float y0_re = p[0].re, y0_im = p[0].im;
    const float y1_re = p[1].re - (l10_re * y0_re - l10_im * y0_im);
    const float y1_im = p[1].im - (l10_re * y0_im + l10_im * y0_re);
    const float y2_re = p[2].re - (l20_re * y0_re - l20_im * y0_im) - (l21_re * y1_re - l21_im * y1_im);
    const float y2_im = p[2].im - (l20_re * y0_im + l20_im * y0_re) - (l21_re * y1_im + l21_im * y1_re);

    /* D z = y, L^H w = z */
    const float w2_re = y2_re / d2, w2_im = y2_im / d2;
    const float z1_re = y1_re / d1, z1_im = y1_im / d1;
    const float w1_re = z1_re - (l21_re * w2_re + l21_im * w2_im);
    const float w1_im = z1_im - (l21_re * w2_im - l21_im * w2_re);
    const float z0_re = y0_re / d0, z0_im = y0_im / d0;
    const float w0_re = z0_re - (l10_re * w1_re + l10_im * w1_im) - (l20_re * w2_re + l20_im * w2_im);
    const float w0_im = z0_im - (l10_re * w1_im - l10_im * w1_re) - (l20_re * w2_im - l20_im * w2_re);

    for (unsigned set = 0; set + 1 < MIC_CLEANER_SETS; set++) {
        memcpy(state->coef[set][k], state->coef[set + 1][k], sizeof(state->coef[set][k]));
    }
    complex_float_t *newest = state->coef[MIC_CLEANER_SETS - 1][k];
    newest[0].re = w0_re; newest[0].im = w0_im;
    newest[1].re = w1_re; newest[1].im = w1_im;
    newest[2].re = w2_re; newest[2].im = w2_im;
}

static void release(mic_cleaner_state_t *state)
{
    state->hold = 0;
    for (unsigned set = 1; set < MIC_CLEANER_SETS; set++) {
        memcpy(state->coef[set], state->coef[0], sizeof(state->coef[0]));
    }
    memset(state->corr_diag, 0, sizeof(state->corr_diag));
    memset(state->corr_off, 0, sizeof(state->corr_off));
    memset(state->cross, 0, sizeof(state->cross));
}

void mic_cleaner_hold(mic_cleaner_state_t *state, unsigned hold)
{
    if (hold) {
        state->hold = MIC_CLEANER_HOLD_STEPS;
    } else if (state->hold) {
        release(state);
    }
}

static void step(mic_cleaner_state_t *state)
{
    const float forget = state->forget;
    const unsigned hold = state->hold;

    state->newest = (state->newest + MIC_CLEANER_TAPS - 1) % MIC_CLEANER_TAPS;
    float *x_time = (float *)state->past[state->newest];
    for (unsigned n = 0; n < MIC_CLEANER_WINDOW; n++) {
        const float w = window(n);
        state->work[n] = state->mic[0][n] * w;
        x_time[n] = state->mic[1][n] * w;
    }
    memset(&state->work[MIC_CLEANER_WINDOW], 0, (MIC_CLEANER_FFT - MIC_CLEANER_WINDOW) * sizeof(float));
    memset(&x_time[MIC_CLEANER_WINDOW], 0, (MIC_CLEANER_FFT - MIC_CLEANER_WINDOW) * sizeof(float));
    complex_float_t *d = fft_f32_forward(state->work, MIC_CLEANER_FFT);
    fft_f32_forward(x_time, MIC_CLEANER_FFT);

    const complex_float_t *x0 = state->past[state->newest];
    const complex_float_t *x1 = state->past[(state->newest + 1) % MIC_CLEANER_TAPS];
    const complex_float_t *x2 = state->past[(state->newest + 2) % MIC_CLEANER_TAPS];

    /* Band 0 holds the DC and the Nyquist band of the real FFT: no speech there */
    d[0].re = 0.0f;
    d[0].im = 0.0f;
    for (unsigned k = 1; k < MIC_CLEANER_BINS; k++) {
        const complex_float_t a = x0[k], b = x1[k], c = x2[k], y = d[k];
        const complex_float_t *w = state->coef[hold ? 0 : 1][k];

        /* d - sum conj(w[i]) x[i], with coefficients that do not know this step */
        d[k].re = y.re - (w[0].re * a.re + w[0].im * a.im) - (w[1].re * b.re + w[1].im * b.im)
                  - (w[2].re * c.re + w[2].im * c.im);
        d[k].im = y.im - (w[0].re * a.im - w[0].im * a.re) - (w[1].re * b.im - w[1].im * b.re)
                  - (w[2].re * c.im - w[2].im * c.re);

        if (hold) {
            continue;
        }
        float *diag = state->corr_diag[k];
        diag[0] = forget * diag[0] + a.re * a.re + a.im * a.im;
        diag[1] = forget * diag[1] + b.re * b.re + b.im * b.im;
        diag[2] = forget * diag[2] + c.re * c.re + c.im * c.im;
        complex_float_t *off = state->corr_off[k];
        off[0].re = forget * off[0].re + a.re * b.re + a.im * b.im;
        off[0].im = forget * off[0].im + a.im * b.re - a.re * b.im;
        off[1].re = forget * off[1].re + a.re * c.re + a.im * c.im;
        off[1].im = forget * off[1].im + a.im * c.re - a.re * c.im;
        off[2].re = forget * off[2].re + b.re * c.re + b.im * c.im;
        off[2].im = forget * off[2].im + b.im * c.re - b.re * c.im;
        complex_float_t *p = state->cross[k];
        p[0].re = forget * p[0].re + a.re * y.re + a.im * y.im;
        p[0].im = forget * p[0].im + a.im * y.re - a.re * y.im;
        p[1].re = forget * p[1].re + b.re * y.re + b.im * y.im;
        p[1].im = forget * p[1].im + b.im * y.re - b.re * y.im;
        p[2].re = forget * p[2].re + c.re * y.re + c.im * y.im;
        p[2].im = forget * p[2].im + c.im * y.re - c.re * y.im;
    }

    if (hold) {
        if (hold == 1) {
            release(state);
        } else {
            state->hold = hold - 1;
        }
    } else {
        for (unsigned n = 0; n < MIC_CLEANER_SOLVES; n++) {
            solve_band(state, state->next_solve);
            if (++state->next_solve == MIC_CLEANER_BINS) {
                state->next_solve = 1;
            }
        }
    }

    const float *y_time = fft_f32_inverse(d, MIC_CLEANER_FFT);
    for (unsigned n = 0; n < MIC_CLEANER_HOP; n++) {
        float v = (state->tail[n] + y_time[n] * window(n)) * 2147483648.0f;
        if (v > 2147483520.0f) v = 2147483520.0f;
        if (v < -2147483648.0f) v = -2147483648.0f;
        state->out[n] = (int32_t)v;
        state->tail[n] = y_time[MIC_CLEANER_HOP + n] * window(MIC_CLEANER_HOP + n);
    }
}

void mic_cleaner_process(mic_cleaner_state_t *state,
                         const int32_t mic0[MIC_CLEANER_FRAME],
                         const int32_t mic1[MIC_CLEANER_FRAME],
                         int32_t output[MIC_CLEANER_FRAME])
{
    const int32_t *in[2] = {mic0, mic1};
    for (unsigned ch = 0; ch < 2; ch++) {
        memmove(state->mic[ch], &state->mic[ch][MIC_CLEANER_FRAME],
                (MIC_CLEANER_WINDOW - MIC_CLEANER_FRAME) * sizeof(float));
        /* Both arrays start at a multiple of 8 bytes, as the vector unit needs */
        vect_s32_to_vect_f32(&state->mic[ch][MIC_CLEANER_WINDOW - MIC_CLEANER_FRAME], in[ch],
                             MIC_CLEANER_FRAME, -31);
    }
    /* A step at each second frame gives two frames of output */
    if (state->frames++ & 1) {
        step(state);
        memcpy(output, state->out, MIC_CLEANER_FRAME * sizeof(int32_t));
    } else {
        memcpy(output, &state->out[MIC_CLEANER_FRAME], MIC_CLEANER_FRAME * sizeof(int32_t));
    }
}

#endif
