/*
 * GuestMem.hpp - guest linear address -> guest physical address, by walking the guest's own page tables.
 *
 * Used to read the instruction bytes at a guest's CS:RIP when the CPU raised #UD (the VMCALL check in Vm.cpp). The
 * walker only has to read bytes the CPU has already fetched, so it does not check the U/S, R/W or NX bits, nor the
 * reserved bits; it does report entries that are not present.
 *
 * Supported: paging off; 32-bit 2-level with 4 KiB and 4 MiB (PSE, with PSE-36 address bits) pages; PAE 3-level with
 * 4 KiB and 2 MiB pages; 4-level long mode with 4 KiB, 2 MiB and 1 GiB pages. CR4.LA57 is rejected.
 *
 * Kernel-safe: stdint/stddef only, no allocation, no exceptions, no floating point. Host-tested by tests/guest_mem_test.cpp.
 */
#ifndef RYZENHV_VMM_GUESTMEM_HPP
#define RYZENHV_VMM_GUESTMEM_HPP

#include <stddef.h>
#include <stdint.h>

namespace rhv {
namespace vmm {

/* The guest's paging registers, as the VMCB holds them. */
struct Paging {
    uint64_t cr0;
    uint64_t cr3;
    uint64_t cr4;
    uint64_t efer;
};

/* Reads `len` bytes of guest physical memory at `gpa` into `dst`. Returns 0 on success. */
typedef int (*ReadPhys)(void *ctx, uint64_t gpa, void *dst, size_t len);

enum GmResult : int {
    GM_OK             = 0,
    GM_NOT_PRESENT    = -1,   /* a paging entry on the way has P = 0 */
    GM_NOT_CANONICAL  = -2,   /* long mode: the linear address is not canonical */
    GM_UNSUPPORTED    = -3,   /* CR4.LA57 (5-level paging) */
    GM_BAD_STATE      = -4,   /* EFER.LMA without CR4.PAE: the guest state is illegal */
    GM_READ_FAILED    = -5,   /* ReadPhys failed (page not mapped in the NPT) */
    GM_BAD_ARG        = -6
};

namespace gm {

static const uint64_t CR0_PG     = 1ull << 31;
static const uint64_t CR4_PSE    = 1ull << 4;
static const uint64_t CR4_PAE    = 1ull << 5;
static const uint64_t CR4_LA57   = 1ull << 12;
static const uint64_t EFER_LMA   = 1ull << 10;

static const uint64_t ENT_P      = 1ull << 0;
static const uint64_t ENT_PS     = 1ull << 7;

/* Physical address fields of the entries (bits 51:12 and the large-page bases). */
static const uint64_t ADDR_4K    = 0x000FFFFFFFFFF000ull;
static const uint64_t ADDR_2M    = 0x000FFFFFFFE00000ull;
static const uint64_t ADDR_1G    = 0x000FFFFFC0000000ull;

/* Reads entry `index` of the table at `table` (entries are 4 or 8 bytes, little-endian). */
static inline int readEntry(ReadPhys rd, void *ctx, uint64_t table, uint64_t index, unsigned size, uint64_t *out)
{
    uint8_t buf[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
    if (rd(ctx, table + index * size, buf, size) != 0)
        return GM_READ_FAILED;
    uint64_t v = 0;
    for (unsigned i = 0; i < size; i++)
        v |= (uint64_t)buf[i] << (8 * i);
    *out = v;
    return GM_OK;
}

static inline bool canonical(uint64_t gla)
{
    /* Bits 63:47 must all equal bit 47. */
    const uint64_t top = gla >> 47;
    return top == 0 || top == 0x1FFFF;
}

} // namespace gm

/*
 * Translates `gla` under the paging state `p`. On GM_OK, *gpa is the guest physical address of the byte at `gla`.
 */
static inline int gla2gpa(const Paging &p, uint64_t gla, uint64_t *gpa, ReadPhys rd, void *ctx)
{
    using namespace gm;
    if (!gpa || !rd)
        return GM_BAD_ARG;

    const bool lma = (p.efer & EFER_LMA) != 0;

    if (!(p.cr0 & CR0_PG)) {                        /* paging off: linear is physical */
        *gpa = lma ? gla : (gla & 0xFFFFFFFFull);
        return GM_OK;
    }
    if (p.cr4 & CR4_LA57)
        return GM_UNSUPPORTED;

    uint64_t e = 0;
    int rc;

    if (lma) {
        if (!(p.cr4 & CR4_PAE))
            return GM_BAD_STATE;
        if (!canonical(gla))
            return GM_NOT_CANONICAL;

        /* PML4 */
        uint64_t table = p.cr3 & ADDR_4K;
        if ((rc = readEntry(rd, ctx, table, (gla >> 39) & 0x1FF, 8, &e)) != GM_OK)
            return rc;
        if (!(e & ENT_P))
            return GM_NOT_PRESENT;

        /* PDPT: 1 GiB page when PS is set. */
        table = e & ADDR_4K;
        if ((rc = readEntry(rd, ctx, table, (gla >> 30) & 0x1FF, 8, &e)) != GM_OK)
            return rc;
        if (!(e & ENT_P))
            return GM_NOT_PRESENT;
        if (e & ENT_PS) {
            *gpa = (e & ADDR_1G) | (gla & 0x3FFFFFFFull);
            return GM_OK;
        }

        /* PD: 2 MiB page when PS is set. */
        table = e & ADDR_4K;
        if ((rc = readEntry(rd, ctx, table, (gla >> 21) & 0x1FF, 8, &e)) != GM_OK)
            return rc;
        if (!(e & ENT_P))
            return GM_NOT_PRESENT;
        if (e & ENT_PS) {
            *gpa = (e & ADDR_2M) | (gla & 0x1FFFFFull);
            return GM_OK;
        }

        /* PT */
        table = e & ADDR_4K;
        if ((rc = readEntry(rd, ctx, table, (gla >> 12) & 0x1FF, 8, &e)) != GM_OK)
            return rc;
        if (!(e & ENT_P))
            return GM_NOT_PRESENT;
        *gpa = (e & ADDR_4K) | (gla & 0xFFFull);
        return GM_OK;
    }

    if (p.cr4 & CR4_PAE) {
        /* 32-bit linear address, 3-level tables. CR3 holds the PDPT base in bits 31:5. */
        const uint64_t lin = gla & 0xFFFFFFFFull;
        uint64_t table = p.cr3 & 0xFFFFFFE0ull;
        if ((rc = readEntry(rd, ctx, table, (lin >> 30) & 3, 8, &e)) != GM_OK)
            return rc;
        if (!(e & ENT_P))
            return GM_NOT_PRESENT;

        table = e & ADDR_4K;
        if ((rc = readEntry(rd, ctx, table, (lin >> 21) & 0x1FF, 8, &e)) != GM_OK)
            return rc;
        if (!(e & ENT_P))
            return GM_NOT_PRESENT;
        if (e & ENT_PS) {                           /* 2 MiB pages do not depend on CR4.PSE in PAE mode */
            *gpa = (e & ADDR_2M) | (lin & 0x1FFFFFull);
            return GM_OK;
        }

        table = e & ADDR_4K;
        if ((rc = readEntry(rd, ctx, table, (lin >> 12) & 0x1FF, 8, &e)) != GM_OK)
            return rc;
        if (!(e & ENT_P))
            return GM_NOT_PRESENT;
        *gpa = (e & ADDR_4K) | (lin & 0xFFFull);
        return GM_OK;
    }

    /* 32-bit paging, 2-level tables. CR3 holds the page directory in bits 31:12. */
    const uint64_t lin = gla & 0xFFFFFFFFull;
    uint64_t table = p.cr3 & 0xFFFFF000ull;
    if ((rc = readEntry(rd, ctx, table, (lin >> 22) & 0x3FF, 4, &e)) != GM_OK)
        return rc;
    if (!(e & ENT_P))
        return GM_NOT_PRESENT;
    if ((p.cr4 & CR4_PSE) && (e & ENT_PS)) {        /* 4 MiB page; bits 20:13 are physical bits 39:32 (PSE-36) */
        *gpa = (e & 0xFFC00000ull) | ((e & 0x1FE000ull) << 19) | (lin & 0x3FFFFFull);
        return GM_OK;
    }

    table = e & 0xFFFFF000ull;
    if ((rc = readEntry(rd, ctx, table, (lin >> 12) & 0x3FF, 4, &e)) != GM_OK)
        return rc;
    if (!(e & ENT_P))
        return GM_NOT_PRESENT;
    *gpa = (e & 0xFFFFF000ull) | (lin & 0xFFFull);
    return GM_OK;
}

/*
 * Reads `len` bytes of guest code starting at linear address `gla`. Translates page by page, so an instruction that
 * crosses into the next page works when both pages are mapped. Nothing is written to `buf` on failure except
 * possibly the bytes of the pages that were read.
 */
static inline int fetchBytes(const Paging &p, uint64_t gla, uint8_t *buf, unsigned len, ReadPhys rd, void *ctx)
{
    if (!buf || !rd)
        return GM_BAD_ARG;
    unsigned done = 0;
    while (done < len) {
        const uint64_t cur = gla + done;
        const unsigned inPage = 4096u - (unsigned)(cur & 0xFFF);
        const unsigned n = (len - done) < inPage ? (len - done) : inPage;
        uint64_t gpa = 0;
        int rc = gla2gpa(p, cur, &gpa, rd, ctx);
        if (rc != GM_OK)
            return rc;
        if (rd(ctx, gpa, buf + done, n) != 0)
            return GM_READ_FAILED;
        done += n;
    }
    return GM_OK;
}

} // namespace vmm
} // namespace rhv

#endif /* RYZENHV_VMM_GUESTMEM_HPP */
