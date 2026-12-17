/* Host test only (test_codec_host.c): the libopus names cp_codec.c uses; the AAC path never calls them.
 * SPDX-License-Identifier: GPL-3.0-only */
#ifndef TEST_OPUS_H
#define TEST_OPUS_H
typedef int opus_int32;
typedef short opus_int16;
typedef struct OpusDecoder OpusDecoder;
typedef struct OpusEncoder OpusEncoder;
#define OPUS_OK 0
#define OPUS_APPLICATION_VOIP 2048
#define OPUS_SET_BITRATE(x) 4002, (opus_int32)(x)
static OpusDecoder* opus_decoder_create(opus_int32 fs, int ch, int* e) { (void)fs; (void)ch; *e = -1; return 0; }
static int opus_decode(OpusDecoder* d, const unsigned char* p, opus_int32 n, opus_int16* o, int f, int fec)
{ (void)d; (void)p; (void)n; (void)o; (void)f; (void)fec; return -1; }
static void opus_decoder_destroy(OpusDecoder* d) { (void)d; }
static OpusEncoder* opus_encoder_create(opus_int32 fs, int ch, int app, int* e) { (void)fs; (void)ch; (void)app; *e = -1; return 0; }
static int opus_encoder_ctl(OpusEncoder* e, int req, ...) { (void)e; (void)req; return -1; }
static opus_int32 opus_encode(OpusEncoder* e, const opus_int16* p, int f, unsigned char* o, opus_int32 m)
{ (void)e; (void)p; (void)f; (void)o; (void)m; return -1; }
static void opus_encoder_destroy(OpusEncoder* e) { (void)e; }
#endif
