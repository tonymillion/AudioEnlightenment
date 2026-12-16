// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#include "header.h"

#define HDRMAIN_BITS    0xfffffc00.  // 1111 1111 1111 1111 1111 1100 0000 0000
#define MPEG_BITS       0x00180000.  // 0000 0000 0001 1000 0000 0000 0000 0000
#define LAYER_BITS      0x00060000.  // 0000 0000 0000 0110 0000 0000 0000 0000
#define CRC_BIT         0x00010000.  // 0000 0000 0000 0001 0000 0000 0000 0000
#define BITRATE_BITS    0x0000f000.  // 0000 0000 0000 0000 1111 0000 0000 0000
#define SAMP_BITS       0x00000C00.  // 0000 0000 0000 0000 0000 1100 0000 0000
#define PADING_BIT      0x00000200.  // 0000 0000 0000 0000 0000 0010 0000 0000
#define PRIVATE_BIT     0x00000100.  // 0000 0000 0000 0000 0000 0001 0000 0000
#define MODE_BITS       0x000000C0.  // 0000 0000 0000 0000 0000 0000 1100 0000
#define MODEEXT_BITS    0x00000030.  // 0000 0000 0000 0000 0000 0000 0011 0000
#define COPYRIGHT_BIT   0x00000008.  // 0000 0000 0000 0000 0000 0000 0000 1000
#define ORIGINAL_BIT    0x00000004.  // 0000 0000 0000 0000 0000 0000 0000 0100
#define EMPHASIS_BITS   0x00000003.  // 0000 0000 0000 0000 0000 0000 0000 0011

#define CHECK_BITS      0xfffe0c00

#define MPEG_BITS_1     0x00180000
#define MPEG_BITS_2     0x00100000
#define MPEG_BITS_25    0x00000000

#define LAYER_BITS_1    0x00060000
#define LAYER_BITS_2    0x00040000
#define LAYER_BITS_3    0x00020000

#define MPEGVERSION_BITSHIFT    19
#define LAYER_BITSHIFT          17
#define BITRATE_BITSHIFT        12
#define SAMPLERATE_BITSHIFT     10
#define MODE_BITSHIFT           6
#define MODE_EXT_BITSHIFT       4

const uint32_t BitRates[2][3][16] =
{
    {
        {0 /*free format*/, 32000, 64000, 96000, 128000, 160000, 192000, 224000, 256000, 288000, 320000, 352000, 384000, 416000, 448000, 0},
        {0 /*free format*/, 32000, 48000, 56000,  64000,  80000,  96000, 112000, 128000, 160000, 192000, 224000, 256000, 320000, 384000, 0},
        {0 /*free format*/, 32000, 40000, 48000,  56000,  64000,  80000,  96000, 112000, 128000, 160000, 192000, 224000, 256000, 320000, 0}
    },
    {
        {0 /*free format*/, 32000, 48000, 56000, 64000, 80000, 96000, 112000, 128000, 144000, 160000, 176000, 192000, 224000, 256000, 0},
        {0 /*free format*/,  8000, 16000, 24000, 32000, 40000, 48000,  56000,  64000,  80000,  96000, 112000, 128000, 144000, 160000, 0},
        {0 /*free format*/,  8000, 16000, 24000, 32000, 40000, 48000,  56000,  64000,  80000,  96000, 112000, 128000, 144000, 160000, 0}
    },
};


const uint32_t SampleRates[3][3] =
{
    {
        44100, 48000, 32000
    },
    {
        22050, 24000, 16000
    },
    {
        11025, 12000, 8000
    }
};

// mpeg version, channels -2
/*
const uint32_t SideInfoSize[3][2] =
{
    {
        32, 17
    },
    {
        9, 17
    },
    {
        9, 17
    },
};
*/

int decodeHeader(const uint8_t * bytes, struct Header * pHeader)
{
    pHeader->SideInfoSize       = 0;
    pHeader->AudioDataSize      = 0;
    pHeader->TotalFrameSize     = 0;

    bitstream bs;

    bs.load(bytes, 4);

    // ultimately we want to read 11 bits
    // the next bit defines MPEG2.5
    // but lets ignore that for the moment eh?
    //if((bs.getbits(12) & 0xfff) != 0xfff)
    //    return 0;

    // read the MPEG version
    //if(bs.get1bit())
    //{
    //    pHeader->MpegVersion = MPEG1;
    //}
    //else
    //{
    //    pHeader->MpegVersion = MPEG2;
    //}

    // NOW we are doing MPEG2.5
    // 11-bit frame syncword (0x7FF)
    if ((bs.getbits(11) & 0x7ff) != 0x7ff)
        return 0;

    // 2-bit MPEG Audio version ID: 00 = MPEG 2.5, 01 = reserved, 10 = MPEG 2, 11 = MPEG 1
    uint32_t versionBits = bs.getbits(2);
    switch (versionBits)
    {
        case 0:
            pHeader->MpegVersion = MPEG25;
            break;
        case 2:
            pHeader->MpegVersion = MPEG2;
            break;
        case 3:
            pHeader->MpegVersion = MPEG1;
            break;
        default:
            return 0;
    }

    // get layer, anything other than layer3 is invalid
    int layer = bs.getbits(2);
    switch(layer)
    {
        case 1:
            pHeader->Layer = LAYER3;
            pHeader->SamplesPerFrame = (pHeader->MpegVersion == MPEG1) ? 1152 : 576;
            break;

        case 2:
            if (pHeader->MpegVersion == MPEG25)
                return 0;
            pHeader->Layer = LAYER2;
            pHeader->SamplesPerFrame = 1152;
            break;

        case 3:
            if (pHeader->MpegVersion == MPEG25)
                return 0;
            pHeader->Layer = LAYER1;
            pHeader->SamplesPerFrame = 384;
            break;

        default:
            return 0;
    }

    // read the Protection bit (we use this later)
    // CRCPresent is the opposite because protection_bit=0 means there IS a CRC...
    pHeader->ProtectionBit = bs.get1bit();
    pHeader->CRCPresent = !pHeader->ProtectionBit;


    // read the bitrate index, and get the bitrate out of the array
    pHeader->BitrateIndex = bs.getbits(4);
    if((pHeader->BitrateIndex == 0xf) || (pHeader->BitrateIndex == 0))
    {
        // 16 and 0 are invalid
        // technically 0 isn't invalid, but we can't do it atm
        return 0;
    }

    // MPEG2.5 uses the same bitrates as MPEG2 so no need to extend BitRates, lets just pick 0/1 based on mpeg 1 or not
    uint32_t bitrateTableIndex = (pHeader->MpegVersion == MPEG1) ? 0 : 1;
    pHeader->Bitrate = BitRates[bitrateTableIndex][pHeader->Layer][pHeader->BitrateIndex];
    if (pHeader->Bitrate == 0)
        return 0;

    // read the sample rate index, and grab it
    pHeader->SampleRateIndex = bs.getbits(2);
    if(pHeader->SampleRateIndex == 0x03)
    {
        // 3 is invalid and is used as a check
        return 0;
    }
    pHeader->SampleRate = SampleRates[pHeader->MpegVersion][pHeader->SampleRateIndex];

    // this bit means there is an extra byte on the end of the frame (you'll see later)
    // Or in Layer1 it means an extra 4 bytes :o
    pHeader->PaddingBit = bs.get1bit();

    // lame copyright bit....
    pHeader->PrivateBit = bs.get1bit();

    pHeader->Mode           = bs.getbits(2);
    pHeader->Mode_Extension = bs.getbits(2);
    if(pHeader->Mode != MODE_JOINT_STEREO)
        pHeader->Mode_Extension = 0;

    if(pHeader->Mode == MODE_MONO)
    {
        pHeader->Channels = 1;
    }
    else
    {
        pHeader->Channels = 2;
    }

    pHeader->Copyright          = bs.get1bit();
    pHeader->Original           = bs.get1bit();

    pHeader->Emphasis           = bs.getbits(2);
    if(pHeader->Emphasis == EMPH_RESERVED)
        return 0;
    if(pHeader->Emphasis != EMPH_NONE)
    {
        //DLog("Holy crap this track has emphasis!!!\n");
    }

    if(pHeader->Layer == LAYER3)
    {
        if(pHeader->MpegVersion == MPEG1)
        {
            if(pHeader->Channels == 1)
                pHeader->SideInfoSize = 17;
            else
                pHeader->SideInfoSize = 32;
        }
        else
        {
            if(pHeader->Channels == 1)
                pHeader->SideInfoSize = 9;
            else
                pHeader->SideInfoSize = 17;
        }

        uint32_t base = (pHeader->MpegVersion == MPEG1) ? 144 : 72;
        pHeader->TotalFrameSize = ((base * pHeader->Bitrate) / pHeader->SampleRate) + pHeader->PaddingBit;
    }
    else if(pHeader->Layer == LAYER2)
    {
        pHeader->SideInfoSize = 0;
        pHeader->TotalFrameSize = ((144 * pHeader->Bitrate) / pHeader->SampleRate) + pHeader->PaddingBit;
    }
    else // LAYER1
    {
        pHeader->SideInfoSize = 0;
        pHeader->TotalFrameSize = (((12 * pHeader->Bitrate) / pHeader->SampleRate) + pHeader->PaddingBit) * 4;
    }

    // Max valid frame size is 1729 bytes (Layer II 384 kbps @ 32 kHz + 1 padding byte)
    if(pHeader->TotalFrameSize > 1729)
        return 0;

    uint32_t headerOverhead = 4;    // for the header
    if(pHeader->CRCPresent)         // if a CRC is present this adds 2 bytes
        headerOverhead += 2;
    headerOverhead += pHeader->SideInfoSize;    // finally add on the size info size

    // reject if we worked out a frame size that is LESS than the minimum required data for a MPEG frame
    // currently this works out to 13 bytes...
    if(pHeader->TotalFrameSize < headerOverhead)
        return 0;

    //if (pHeader->TotalFrameSize < 14) {
    //  return 0; //(size too small possibly - actually should have been 13)
    //}

    pHeader->AudioDataSize  =  pHeader->TotalFrameSize - headerOverhead;

    return 1;
}
