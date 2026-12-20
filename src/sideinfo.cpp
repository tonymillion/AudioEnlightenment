// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#include "sideinfo.h"

// TODO: more checks in here please!

int decodeSideInfo(const uint8_t * data, const Header & head, SideInfo * si)
{
    bitstream   bs;
    uint32_t ch, gr, scfsi_band, region;

    bs.load(data, head.SideInfoSize);

    //memset(si, 0, sizeof(SideInfo));

    // reset the part23length here
    // its easier to just do it all in one go than to mess about
    si->grinf[0][0].Part23Length = 0;
    si->grinf[0][1].Part23Length = 0;
    si->grinf[1][0].Part23Length = 0;
    si->grinf[1][1].Part23Length = 0;

    if(head.MpegVersion == MPEG1)
    {
        si->MainDataBegin = bs.getbits(9);
        // maximum of 511 (2^9 - 1)
        if(si->MainDataBegin > 511)
            return 0;

        if(head.Channels == 1)
            si->PrivateBits = bs.getbits(5);
        else
            si->PrivateBits = bs.getbits(3);

        for(ch=0; ch<head.Channels; ch++)
            for(scfsi_band=0; scfsi_band<4; scfsi_band++)
                si->ScfSi[ch][scfsi_band] = bs.get1bit();

        for(gr=0; gr<2; gr++)
        {
            for(ch=0; ch<head.Channels; ch++)
            {
                si->grinf[gr][ch].Part23Length                  = bs.getbits(12);
                si->grinf[gr][ch].BigValues                     = bs.getbits(9);
                // BigValues can't be more than 288 apparently
                if(si->grinf[gr][ch].BigValues > 288)
                    return 0;

                si->grinf[gr][ch].GlobalGain                    = bs.getbits(8);
                si->grinf[gr][ch].ScalefacCompress              = bs.getbits(4);

                si->grinf[gr][ch].WindowSwitchingFlag           = bs.get1bit();
                if(si->grinf[gr][ch].WindowSwitchingFlag == 1)
                {
                    si->grinf[gr][ch].BlockType                 = bs.getbits(2);
                    // Block type 0 is invalid
                    if(si->grinf[gr][ch].BlockType == 0)
                        return 0;

                    si->grinf[gr][ch].MixedBlockFlag            = bs.get1bit();

                    si->grinf[gr][ch].TableSelect[0]            = bs.getbits(5);
                    si->grinf[gr][ch].TableSelect[1]            = bs.getbits(5);
                    si->grinf[gr][ch].TableSelect[2]            = 0;

                    si->grinf[gr][ch].SubblockGain[0]           = bs.getbits(3);
                    si->grinf[gr][ch].SubblockGain[1]           = bs.getbits(3);
                    si->grinf[gr][ch].SubblockGain[2]           = bs.getbits(3);

                    // not used in short blocks
                    if( (si->grinf[gr][ch].BlockType == BLOCKTYPE_3WIN) &&
                        (si->grinf[gr][ch].MixedBlockFlag == 0) )
                    {
                        si->grinf[gr][ch].Region0Count          = 8;
                    }
                    else
                        si->grinf[gr][ch].Region0Count          = 7;

                    si->grinf[gr][ch].Region1Count              = 20 - si->grinf[gr][ch].Region0Count;
                }
                else
                {
                    si->grinf[gr][ch].BlockType                 = 0;
                    si->grinf[gr][ch].MixedBlockFlag            = 0;

                    si->grinf[gr][ch].TableSelect[0]            = bs.getbits(5);
                    si->grinf[gr][ch].TableSelect[1]            = bs.getbits(5);
                    si->grinf[gr][ch].TableSelect[2]            = bs.getbits(5);

                    si->grinf[gr][ch].SubblockGain[0]           = 0;
                    si->grinf[gr][ch].SubblockGain[1]           = 0;
                    si->grinf[gr][ch].SubblockGain[2]           = 0;

                    si->grinf[gr][ch].Region0Count              = bs.getbits(4);
                    si->grinf[gr][ch].Region1Count              = bs.getbits(3);

                    // OLD: make sure the regions sum to 22 or less
                    // UPDATE: this should be 20 not 22 ISO spec says Region0Count and Region1Count
                    // are both ONE LESS than the actual values so they should never be more than 20 + (2*1 LESS = 2) == 22
                    // so in other words, this shoiuld be >20 to error
                    //if( (si->grinf[gr][ch].Region0Count + si->grinf[gr][ch].Region1Count) > 20 )
                    //    return 0;
                }

                si->grinf[gr][ch].PreFlag                       = bs.get1bit();
                si->grinf[gr][ch].ScalefacScale                 = bs.get1bit();
                si->grinf[gr][ch].Count1Table_Select            = bs.get1bit();
            }
        }
    }
    else
    {
        si->MainDataBegin = bs.getbits(8);

        if(head.Channels == 1)
            si->PrivateBits = bs.get1bit();
        else
            si->PrivateBits = bs.getbits(2);

        gr=0;

        for(ch=0; ch<head.Channels; ch++)
        {
            si->grinf[gr][ch].Part23Length                  = bs.getbits(12);
            si->grinf[gr][ch].BigValues                     = bs.getbits(9);
            // BigValues can't be more than 288 apparently
            if(si->grinf[gr][ch].BigValues > 288)
                return 0;

            si->grinf[gr][ch].GlobalGain                    = bs.getbits(8);
            si->grinf[gr][ch].ScalefacCompress              = bs.getbits(9);

            si->grinf[gr][ch].WindowSwitchingFlag           = bs.get1bit();
            if(si->grinf[gr][ch].WindowSwitchingFlag == 1)
            {
                si->grinf[gr][ch].BlockType                 = bs.getbits(2);
                // Block type 0 is invalid
                if(si->grinf[gr][ch].BlockType == 0)
                    return 0;

                si->grinf[gr][ch].MixedBlockFlag            = bs.get1bit();

                si->grinf[gr][ch].TableSelect[0]            = bs.getbits(5);
                si->grinf[gr][ch].TableSelect[1]            = bs.getbits(5);
                si->grinf[gr][ch].TableSelect[2]            = 0;

                si->grinf[gr][ch].SubblockGain[0]           = bs.getbits(3);
                si->grinf[gr][ch].SubblockGain[1]           = bs.getbits(3);
                si->grinf[gr][ch].SubblockGain[2]           = bs.getbits(3);

                // not used in short blocks
                if( (si->grinf[gr][ch].BlockType == BLOCKTYPE_3WIN) &&
                    (si->grinf[gr][ch].MixedBlockFlag == 0) )
                {
                    si->grinf[gr][ch].Region0Count          = 8;
                }
                else
                    si->grinf[gr][ch].Region0Count          = 7;

                si->grinf[gr][ch].Region1Count              = 20 - si->grinf[gr][ch].Region0Count;
            }
            else
            {
                si->grinf[gr][ch].BlockType                 = 0;
                si->grinf[gr][ch].MixedBlockFlag            = 0;

                si->grinf[gr][ch].SubblockGain[0]           = 0;
                si->grinf[gr][ch].SubblockGain[1]           = 0;
                si->grinf[gr][ch].SubblockGain[2]           = 0;
                for(region = 0; region < 3; region++)
                {
                    si->grinf[gr][ch].TableSelect[region]   = bs.getbits(5);
                }

                si->grinf[gr][ch].Region0Count              = bs.getbits(4);
                si->grinf[gr][ch].Region1Count              = bs.getbits(3);
                // OLD: make sure the regions sum to 22 or less
                // UPDATE: this should be 20 not 22 ISO spec says Region0Count and Region1Count
                // are both ONE LESS than the actual values so they should never be more than 20 + (2*1 LESS = 2) == 22
                // so in other words, this shoiuld be >20 to error
                //if( (si->grinf[gr][ch].Region0Count + si->grinf[gr][ch].Region1Count) > 20 )
                //    return 0;
            }

            si->grinf[gr][ch].ScalefacScale                 = bs.get1bit();
            si->grinf[gr][ch].Count1Table_Select            = bs.get1bit();
        }
    }

    return 1;
}
