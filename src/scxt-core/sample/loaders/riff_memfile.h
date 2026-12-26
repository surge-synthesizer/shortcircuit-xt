/*
 * Shortcircuit XT - a Surge Synth Team product
 *
 * A fully featured creative sampler, available as a standalone
 * and plugin for multiple platforms.
 *
 * Copyright 2019 - 2026, Various authors, as described in the github
 * transaction log.
 *
 * This source file and all other files in the shortcircuit-xt repo outside of
 * `libs/` are licensed under the MIT license, available in the
 * file LICENSE or at https://opensource.org/license/mit.
 *
 * As some dependencies of ShortcircuitXT are released under the GNU General
 * Public License 3, if you distribute a binary of ShortcircuitXT
 * without breaking those dependencies, the combined work must be
 * distributed under GPL3.
 *
 * ShortcircuitXT is inspired by, and shares a small amount of code with,
 * the commercial product Shortcircuit 1 and 2, released by VemberTech
 * in the mid 2000s. The code for Shortcircuit 2 was opensourced in
 * 2020 at the outset of this project.
 *
 * All source for ShortcircuitXT is available at
 * https://github.com/surge-synthesizer/shortcircuit-xt
 */

#ifndef SCXT_SRC_SCXT_CORE_SAMPLE_LOADERS_RIFF_MEMFILE_H
#define SCXT_SRC_SCXT_CORE_SAMPLE_LOADERS_RIFF_MEMFILE_H

#include <list>
#include <cstring>
#include <cstdio>
#include <cstdint>
#include <cassert>

#include "sst/basic-blocks/mechanics/endian-ops.h"

// @TODO: Consistent Names
namespace scxt::sample::loaders
{

struct riffheader
{
    uint32_t id = 0;
    uint32_t datasize = 0;
}; // We use the size of this to scan the file so don't make datasize a size_t

enum mfseek
{
    mf_FromStart = 0,
    mf_FromCurrent,
    mf_FromEnd,
}; // class intended to parse memory mapped RIFF-files

class RIFFMemFile
{
  public:
    RIFFMemFile()
    {
        data = nullptr;
        size = 0;
        loc = 0;
    }
    RIFFMemFile(const void *data, size_t datasize)
    {
        assert(data);
        assert(datasize);
        this->data = (char *)data;
        this->size = datasize;
        loc = 0;
        StartStack.push_front(0);
        EndStack.push_front(datasize);
    }

    bool useWaveEndian{true};
    size_t readWaveEndianLittle(uint32_t inp)
    {
        if (useWaveEndian)
            return sst::basic_blocks::mechanics::endian_read_int32LE(inp);
        else
            return sst::basic_blocks::mechanics::endian_read_int32BE(inp);
    }
    size_t readWaveEndianBig(uint32_t inp)
    {
        if (useWaveEndian)
            return sst::basic_blocks::mechanics::endian_read_int32BE(inp);
        else
            return sst::basic_blocks::mechanics::endian_read_int32LE(inp);
    }

    virtual char Peek()
    {
        assert(data);
        if ((loc < size) && (loc >= 0))
            return data[loc];
        return 0;
    }

    bool Read(void *buffer, size_t s)
    {
        if (s > bytesRemaining()) // not s + loc > size, which can wrap
            return false;
        memcpy(buffer, data + loc, s);
        loc += s;
        return true;
    }

    bool SkipPSTRING()
    {
        if (loc >= size)
            return false;
        unsigned char length = (*(unsigned char *)(data + loc)) + 1;
        if (length & 1)
            length++; // IFF 16-bit alignment
        if ((length + loc) > size)
            return false;
        loc += length;
        return true;
    }

    uint32_t ReadDWORD()
    {
        if ((4 + loc) > size)
            return 0;
        // uint32_t must be aligned so this old cast doesn't work quite properly
        // uint32_t val = *(uint32_t *)(data + loc);
        uint32_t val;
        memcpy((void *)&val, (void *)(data + loc), sizeof(uint32_t));
        // assert(val == *(uint32_t *)(data + loc));
        loc += 4;
        return val;
    }

    uint32_t ReadDWORDBE()
    {
        if ((4 + loc) > size)
            return 0;
        uint32_t val = *(uint32_t *)(data + loc);
        loc += 4;
        return sst::basic_blocks::mechanics::endian_read_int32BE(val);
    }

    void WriteDWORD(uint32_t dw)
    {
        if ((4 + loc) > size)
            return;
        *(uint32_t *)(data + loc) = dw;
        loc += 4;
    }

    void WriteDWORDBE(uint32_t dw)
    {
        if ((4 + loc) > size)
            return;
        *(uint32_t *)(data + loc) = sst::basic_blocks::mechanics::endian_write_int32BE(dw);
        loc += 4;
    }

    unsigned short ReadWORD()
    {
        if ((2 + loc) > size)
            return 0;
        unsigned short val = *(unsigned short *)(data + loc);
        loc += 2;
        return val;
    }

    void *ReadPtr(size_t s) // moves loc like read, but it returns a pointer to the memory instead
                            // of copying it
    {
        if (s > bytesRemaining())
            return nullptr;
        void *ptr = data + loc;
        loc += s;
        return ptr;
    }

    void *GetPtr()
    {
        void *ptr = data + loc;
        return ptr;
    }

    size_t TellI() const { return loc; }

    size_t bytesRemaining() const { return (loc < size) ? (size - loc) : 0; }

    // Never trust a file-supplied chunk size: clamp a proposed child-chunk end
    // offset to the enclosing chunk's end and the file size.
    size_t clampChildEnd(size_t proposedEnd) const
    {
        size_t parentEnd = EndStack.empty() ? size : EndStack.front();
        if (proposedEnd > parentEnd)
            proposedEnd = parentEnd;
        if (proposedEnd > size)
            proposedEnd = size;
        return proposedEnd;
    }

    size_t SeekI(size_t pos, int mode = mf_FromStart)
    {
        switch ((mfseek)mode)
        {
        case mf_FromStart:
            loc = pos;
            break;

        case mf_FromCurrent:
            loc += pos;
            break;

        case mf_FromEnd:
            loc = size + pos;
            break;
        }
        return loc;
    }

    bool riff_descend_RIFF_or_LIST(int tag, size_t *datasize, unsigned int entry = 0)
    {
        char *cv = (char *)&tag;
        int rtag = (cv[0] << 24) + (cv[1] << 16) + (cv[2] << 8) + cv[3];
        assert((loc & 1) == 0); // assure block unsigned short alignment (2-bytes)
        riffheader rh;
        while (!Eob())
        {
            if (!Read(&rh, sizeof(riffheader)))
                return false;
            if ((rh.id == 'FFIR') || (rh.id == 'TSIL'))
            {
                uint32_t subtag;
                if (!Read(&subtag, 4))
                    return false;
                if (subtag == rtag)
                {
                    if (entry)
                    {
                        entry--;
                        SeekI(-4, mf_FromCurrent);
                    }
                    else
                    {
                        if (datasize)
                            *datasize = rh.datasize - 4; // don't include the subid
                        return true;
                    }
                }
                else
                {
                    SeekI(-4, mf_FromCurrent);
                }
            }

            if (!SeekI(rh.datasize + (rh.datasize & 1), mf_FromCurrent))
                return false;
            // +1 if odd to align on unsigned short
        }
        return false;
    }

    bool iff_descend_FORM(int tag, int *datasize)
    {
        char *cv = (char *)&tag;
        int rtag = (cv[0] << 24) + (cv[1] << 16) + (cv[2] << 8) + cv[3];

        assert((loc & 1) == 0); // assure block unsigned short alignment (2-bytes)
        riffheader rh;
        while (!Eof())
        {
            if (!Read(&rh, sizeof(riffheader)))
                return false;
            rh.datasize = sst::basic_blocks::mechanics::swap_endian_32(rh.datasize);
            if (rh.id == 'MROF')
            {
                uint32_t subtag;
                if (!Read(&subtag, 4))
                    return false;
                if (subtag == rtag)
                {
                    if (datasize)
                        *datasize = rh.datasize; // don't include the subid
                    return true;
                }
                else
                {
                    SeekI(-4, mf_FromCurrent);
                }
            }

            if (!SeekI(rh.datasize + (rh.datasize & 1), mf_FromCurrent))
                return false;
            // +1 if odd to align on unsigned short
        }
        return false;
    }

    bool riff_descend(int tag, size_t *datasize)
    {
        char *cv = (char *)&tag;
        int rtag = (cv[0] << 24) + (cv[1] << 16) + (cv[2] << 8) + cv[3];
        assert((loc & 1) == 0); // assure block unsigned short alignment (2-bytes)
        riffheader rh;
        while (!Eob())
        {
            if (!Read(&rh, sizeof(riffheader)))
                return false;
            if (rh.id == rtag)
            {
                if (datasize)
                    *datasize = rh.datasize;
                return true;
            }

            if (!SeekI(rh.datasize + (rh.datasize & 1), mf_FromCurrent))
                return false;
            // +1 if odd to align on unsigned short
        }
        return false;
    }

    bool riff_descend(int *tag, size_t *datasize)
    {
        assert((loc & 1) == 0); // assure block unsigned short alignment (2-bytes)
        riffheader rh;

        if (!Read(&rh, sizeof(riffheader)))
            return false;

        if (tag)
            *tag = sst::basic_blocks::mechanics::endian_read_int32BE(rh.id);
        if (datasize)
            *datasize = rh.datasize;
        return true;
    }

    // NEW Start

    /*
     * This exists because the old code of *(int *)(ptr) threw correct int alignment
     * errors on mac arm etc...
     */
    int32_t int32FromPointer(const char *ptr)
    {
        static_assert(sizeof(int32_t) == 4, "int32_t must be 4 bytes");
        int32_t tmp;
        memcpy(&tmp, ptr, sizeof(int32_t));
        return tmp;
    }

    bool RIFFPeekChunk(int *Tag = nullptr, size_t *DataSize = nullptr, bool *HasSubchunks = nullptr,
                       int *LISTTag = nullptr) // Get the Tag & size without affecting the locator
    {
        assert((loc & 1) == 0); // assure block unsigned short alignment (2-bytes)
        if ((loc + 8) > EndStack.front())
            return false;
        int ChunkTag =
            sst::basic_blocks::mechanics::endian_read_int32BE(int32FromPointer(data + loc));
        if (Tag)
            *Tag = ChunkTag;

        size_t dataSize = readWaveEndianLittle(int32FromPointer(data + loc + 4));
        if (DataSize)
            *DataSize = dataSize;
        bool hasSubchunks = (ChunkTag == 'RIFF') || (ChunkTag == 'LIST');
        if (HasSubchunks)
            *HasSubchunks = hasSubchunks;
        if (LISTTag)
        {
            if (hasSubchunks)
                *LISTTag = sst::basic_blocks::mechanics::endian_read_int32BE(
                    int32FromPointer(data + loc + 8));
            else
                *LISTTag = 0;
        }

        if ((loc + 8 + dataSize) > EndStack.front())
        {
            invalid();
            return false;
        }

        return true;
    }

    void invalid() const
    {
        char txt[1024];
        snprintf(txt, 1024, "Invalid RIFF-structure.\n\nOffset: 0x%X", (unsigned int)loc);
        // TODO: Fix This error condition
    }

    bool RIFFIsContainer() // Returns true if the following Chunk is RIFF or LIST
    {
        assert((loc & 1) == 0); // assure block unsigned short alignment (2-bytes)
        if ((loc + 8) > EndStack.front())
            return false;
        int ChunkTag =
            sst::basic_blocks::mechanics::endian_read_int32BE(int32FromPointer(data + loc));
        return (ChunkTag == 'RIFF') || (ChunkTag == 'LIST');
    }

    void *RIFFReadChunk(int *Tag = nullptr,
                        size_t *DataSize = nullptr) // Read chunk & forward locator
    {
        assert((loc & 1) == 0); // assure block unsigned short alignment (2-bytes)
        if ((loc + 8) > EndStack.front())
            return nullptr;
        size_t chunksize = readWaveEndianLittle(int32FromPointer(data + loc + 4));
        if (Tag)
            *Tag = sst::basic_blocks::mechanics::endian_read_int32BE(int32FromPointer(data + loc));
        if (DataSize)
            *DataSize = chunksize;
        void *dataptr = data + loc + 8;
        if ((loc + 8 + chunksize) > EndStack.front())
        {
            invalid();
            return nullptr;
        }
        loc += 8 + chunksize;
        if (loc & 1)
            loc++; // Add 1 if odd
        return dataptr;
    }

    bool RIFFSkipChunk(int *Tag = nullptr, size_t *DataSize = nullptr)
    {
        assert((loc & 1) == 0); // assure block unsigned short alignment (2-bytes)
        if ((loc + 8) > EndStack.front())
            return false;
        size_t ChunkSize = readWaveEndianLittle(int32FromPointer(data + loc + 4));
        if (Tag)
            *Tag = sst::basic_blocks::mechanics::endian_read_int32BE(int32FromPointer(data + loc));
        if (DataSize)
            *DataSize = ChunkSize;
        if ((loc + 8 + ChunkSize) > EndStack.front())
        {
            invalid();
            return false;
        }
        loc += 8 + ChunkSize;
        if (loc & 1)
            loc++; // Add 1 if odd
        return true;
    }

    bool RIFFAscend(bool Rewind = false)
    {
        assert(!(StartStack.empty() || EndStack.empty()));

        if (!Rewind)
            loc = EndStack.front();

        StartStack.pop_front();
        EndStack.pop_front();

        assert(!(StartStack.empty() || EndStack.empty()));

        if (Rewind)
            loc = StartStack.front();

        return true;
    }

    bool RIFFDescend(int *LISTtag = nullptr,
                     size_t *datasize = nullptr) // Descend into the chunk at the current location
    {
        assert((loc & 1) == 0); // assure block unsigned short alignment (2-bytes)
        if ((loc + 12) > EndStack.front())
            return false;
        int Tag = sst::basic_blocks::mechanics::endian_read_int32BE(int32FromPointer(data + loc));
        if ((Tag != 'LIST') && (Tag != 'RIFF'))
            return false;
        size_t chunksize = readWaveEndianLittle(int32FromPointer(data + loc + 4));
        if (chunksize < 4) // must hold at least the 4-byte LIST/RIFF subtype
            return false;
        int LISTTag =
            sst::basic_blocks::mechanics::endian_read_int32BE(int32FromPointer(data + loc + 8));
        loc += 12;

        StartStack.push_front(loc);
        EndStack.push_front(clampChildEnd(loc + (chunksize - 4)));

        if (datasize)
            *datasize = chunksize - 4;
        if (LISTtag)
            *LISTtag = LISTTag;
        return true;
    }

    bool
    RIFFDescendSearch(int tag, size_t *datasize = nullptr,
                      unsigned int entry =
                          0) // Descend into a chunk by searching for it (sequentially if desired)
    {
        assert((loc & 1) == 0); // assure block unsigned short alignment (2-bytes)
        riffheader rh;
        while (!Eob())
        {
            if (!Read(&rh, sizeof(riffheader)))
                return false;
            rh.id = sst::basic_blocks::mechanics::endian_read_int32BE(rh.id);
            rh.datasize = readWaveEndianLittle(rh.datasize);
            if ((rh.id == 'RIFF') || (rh.id == 'LIST'))
            {
                uint32_t subtag;
                if (!Read(&subtag, 4))
                    return false;
                subtag = sst::basic_blocks::mechanics::endian_read_int32BE(subtag);
                if (subtag == tag)
                {
                    if (entry)
                    {
                        entry--;
                        SeekI(-4, mf_FromCurrent);
                    }
                    else
                    {
                        if (rh.datasize < 4) // must hold at least the 4-byte subtype
                            return false;
                        if (datasize)
                            *datasize = rh.datasize - 4; // don't include the subid
                        StartStack.push_front(loc);
                        EndStack.push_front(clampChildEnd(loc + (rh.datasize - 4)));
                        return true;
                    }
                }
                else
                {
                    SeekI(-4, mf_FromCurrent);
                }
            }

            if (!SeekI(rh.datasize + (rh.datasize & 1), mf_FromCurrent))
                return false;
            // +1 if odd to align on unsigned short
        }
        return false;
    }

    uint32_t RIFFGetFileType() // Read the ID of the RIFF chunk
    {
        if (size < 12)
            return 0;
        return sst::basic_blocks::mechanics::endian_read_int32BE(int32FromPointer(data + 8));
    };

    bool RIFFCreateChunk(uint32_t tag, void *indata, size_t datasize)
    {
        if ((8 + loc + datasize) > size)
        {
            invalid();
            return false;
        }
        *(uint32_t *)(data + loc) = sst::basic_blocks::mechanics::endian_write_int32BE(tag);
        loc += 4;
        *(uint32_t *)(data + loc) = sst::basic_blocks::mechanics::endian_write_int32LE(datasize);
        loc += 4;

        memcpy(data + loc, indata, datasize);
        loc += datasize;

        return true;
    }

    bool RIFFCreateLISTHeader(uint32_t tag, size_t subsize)
    {
        if ((12 + loc + subsize) > size)
        {
            invalid();
            return false;
        }
        *(uint32_t *)(data + loc) = sst::basic_blocks::mechanics::endian_write_int32BE('LIST');
        *(uint32_t *)(data + loc + 4) =
            sst::basic_blocks::mechanics::endian_write_int32LE(subsize + 4);
        *(uint32_t *)(data + loc + 8) = sst::basic_blocks::mechanics::endian_write_int32BE(tag);
        loc += 12;
        return true;
    }

    static size_t RIFFTextChunkSize(const char *txt)
    {
        if (!txt)
            return 0;
        if (!txt[0])
            return 0;
        size_t datasize = strlen(txt) + 1;
        if (datasize & 1)
            datasize++;
        return datasize + 8;
    }

    bool RIFFCreateTextChunk(uint32_t tag, const char *txt)
    {
        // skip chunk if string is null/empty
        if (!txt)
            return true;
        if (!txt[0])
            return true;

        size_t datasize = strlen(txt) + 1; // Make room for the terminating \0
        if (datasize & 1)
            datasize++; // Force 2-byte alignment

        if ((8 + loc + datasize) > size)
        {
            invalid();
            return false;
        }
        *(uint32_t *)(data + loc) = sst::basic_blocks::mechanics::endian_write_int32BE(tag);
        *(uint32_t *)(data + loc + 4) =
            sst::basic_blocks::mechanics::endian_write_int32LE(datasize);
        loc += 8;

        memset(data + loc, 0, datasize);
        strncpy(data + loc, txt, datasize);
        loc += datasize;

        return true;
    }

    // New End
    bool iff_descend(uint32_t tag, int *datasize)
    {
        char *cv = (char *)&tag;
        int rtag = (cv[0] << 24) + (cv[1] << 16) + (cv[2] << 8) + cv[3];
        assert((loc & 1) == 0); // assure block unsigned short alignment (2-bytes)
        riffheader rh;
        while (!Eof())
        {
            if (!Read(&rh, sizeof(riffheader)))
                return false;
            rh.id = readWaveEndianBig(rh.id);
            rh.datasize = readWaveEndianLittle(rh.datasize);
            if (rh.id == rtag)
            {
                if (datasize)
                    *datasize = rh.datasize;
                return true;
            }

            if (!SeekI(rh.datasize + (rh.datasize & 1), mf_FromCurrent))
                return false;
            // +1 if odd to align on unsigned short
        }
        return false;
    }

    bool Eof() const { return (loc > size); }
    bool Eob() const { return (loc > size) || (loc > EndStack.front()); }

    static void tagToFourCC(uint32_t tag, char fcc[4])
    {
        for (auto i = 0; i < 4; ++i)
        {
            fcc[3 - i] = (char)(tag & 0xFF);
            tag = tag >> 8;
        }
    }

    void tagToFourCCStr(uint32_t tag, char fcc[5])
    {
        for (auto i = 0; i < 4; ++i)
        {
            fcc[3 - i] = (char)(tag & 0xFF);
            tag = tag >> 8;
        }
        fcc[4] = 0;
    }

  private:
    size_t loc, size;
    std::list<size_t> StartStack;
    std::list<size_t> EndStack;
    char *data;
};

} // namespace scxt::sample::loaders

#endif // __SCXT_MEMFILE_H