/* Host test only (test_codec_host.c): FAAD2 2.11.2's API as cp_codec.c uses it. SPDX-License-Identifier: GPL-3.0-only */
#ifndef TEST_NEAACDEC_H
#define TEST_NEAACDEC_H
#define FAAD_FMT_16BIT 1
#define FAAD_FMT_24BIT 2
#define FAAD_FMT_32BIT 3
typedef void* NeAACDecHandle;
typedef struct {
    unsigned char defObjectType;
    unsigned long defSampleRate;
    unsigned char outputFormat;
    unsigned char downMatrix;
    unsigned char useOldADTSFormat;
    unsigned char dontUpSampleImplicitSBR;
} NeAACDecConfiguration, *NeAACDecConfigurationPtr;
typedef struct {
    unsigned long bytesconsumed;
    unsigned long samples;
    unsigned char channels;
    unsigned char error;
    unsigned long samplerate;
} NeAACDecFrameInfo;
NeAACDecHandle NeAACDecOpen(void);
NeAACDecConfigurationPtr NeAACDecGetCurrentConfiguration(NeAACDecHandle h);
unsigned char NeAACDecSetConfiguration(NeAACDecHandle h, NeAACDecConfigurationPtr c);
char NeAACDecInit2(NeAACDecHandle h, unsigned char* asc, unsigned long n, unsigned long* rate, unsigned char* ch);
void* NeAACDecDecode(NeAACDecHandle h, NeAACDecFrameInfo* info, unsigned char* in, unsigned long n);
void NeAACDecClose(NeAACDecHandle h);
#endif
