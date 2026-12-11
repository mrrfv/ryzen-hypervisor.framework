/*
 * guest_mem_test.cpp - host-side tests for kext/Source/vmm/GuestMem.hpp: the guest page-table walker in every paging mode
 * and page size, fetches that cross a page boundary, non-present entries, LA57 and illegal states.
 *
 * The guest's physical memory is a plain array; the page tables are written into it with the indices of each level,
 * so the expected addresses follow from the architecture, not from the code under test.
 */
#include <stdio.h>
#include <string.h>
#include <vector>

#include "../kext/Source/vmm/GuestMem.hpp"

using namespace rhv::vmm;

namespace {

int fails = 0;
#define CHECK(c)                                                          \
    do {                                                                  \
        if (!(c)) {                                                       \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);           \
            fails++;                                                      \
        }                                                                 \
    } while (0)

const uint64_t P   = 1ull << 0;
const uint64_t RW  = 1ull << 1;
const uint64_t PS  = 1ull << 7;
const uint64_t NX  = 1ull << 63;
const uint64_t LMA = 1ull << 10;
const uint64_t LME = 1ull << 8;
const uint64_t PAE = 1ull << 5;
const uint64_t PSE = 1ull << 4;
const uint64_t LA57 = 1ull << 12;
const uint64_t PG  = 1ull << 31;

/* Fake guest physical memory: 16 MiB, reads outside it fail like an unmapped page. */
struct FakeMem {
    std::vector<uint8_t> bytes;
    size_t reads = 0;
    FakeMem() : bytes(16u << 20, 0) {}

    void put(uint64_t gpa, uint64_t v, unsigned size)
    {
        for (unsigned i = 0; i < size; i++)
            bytes.at((size_t)gpa + i) = (uint8_t)(v >> (8 * i));
    }
    void put64(uint64_t gpa, uint64_t v) { put(gpa, v, 8); }
    void put32(uint64_t gpa, uint32_t v) { put(gpa, v, 4); }
};

int readFake(void *ctx, uint64_t gpa, void *dst, size_t len)
{
    FakeMem *m = static_cast<FakeMem *>(ctx);
    m->reads++;
    if (gpa > m->bytes.size() || len > m->bytes.size() - gpa)
        return -1;
    memcpy(dst, &m->bytes[(size_t)gpa], len);
    return 0;
}

/* Long-mode linear address from the four table indices and the page offset; bit 47 sign-extends. */
uint64_t glaLong(uint64_t i4, uint64_t i3, uint64_t i2, uint64_t i1, uint64_t off)
{
    uint64_t g = (i4 << 39) | (i3 << 30) | (i2 << 21) | (i1 << 12) | off;
    if (g & (1ull << 47))
        g |= 0xFFFFull << 48;
    return g;
}

/* Paging state helpers. */
Paging legacy(uint64_t cr3, uint64_t cr4 = 0) { Paging p = {}; p.cr0 = PG; p.cr3 = cr3; p.cr4 = cr4; return p; }
Paging longMode(uint64_t cr3) { Paging p = {}; p.cr0 = PG; p.cr3 = cr3; p.cr4 = PAE; p.efer = LMA | LME; return p; }

int walk(const Paging &p, uint64_t gla, uint64_t *gpa, FakeMem &m)
{
    *gpa = ~0ull;
    return gla2gpa(p, gla, gpa, readFake, &m);
}

void testPagingOff()
{
    FakeMem m;
    uint64_t g = 0;
    Paging p = {};                                          /* CR0.PG = 0 */
    CHECK(walk(p, 0x12345678, &g, m) == GM_OK && g == 0x12345678);
    /* Outside long mode the linear address is truncated to 32 bits. */
    CHECK(walk(p, 0x1234567890ull, &g, m) == GM_OK && g == 0x34567890);
    /* In long mode it is physical as it is. */
    p.efer = LMA | LME; p.cr4 = PAE;
    CHECK(walk(p, 0xFFFF800000001000ull, &g, m) == GM_OK && g == 0xFFFF800000001000ull);
    CHECK(gla2gpa(p, 0, nullptr, readFake, &m) == GM_BAD_ARG);
}

void testLegacy()
{
    FakeMem m;
    const uint64_t pd = 0x1000, pt = 0x2000;
    uint64_t g = 0;

    /* 4 KiB: gla 0x00403ABC -> PD[1] -> PT[3] -> page 0x7000. */
    m.put32(pd + 4 * 1, pt | P | RW);
    m.put32(pt + 4 * 3, 0x7000 | P | RW);
    CHECK(walk(legacy(pd), 0x00403ABC, &g, m) == GM_OK && g == 0x7ABC);
    /* A 32-bit linear address: the high bits of a 64-bit value are ignored. */
    CHECK(walk(legacy(pd), 0x1'00403ABCull, &g, m) == GM_OK && g == 0x7ABC);

    /* Entries not present. */
    m.put32(pd + 4 * 2, 0);
    CHECK(walk(legacy(pd), 0x00803ABC, &g, m) == GM_NOT_PRESENT);
    m.put32(pt + 4 * 4, 0x8000);                           /* present = 0 for PT[4] */
    CHECK(walk(legacy(pd), 0x00404000, &g, m) == GM_NOT_PRESENT);

    /* 4 MiB with CR4.PSE: PDE[1] = base 0x800000, PSE-36 bit 13 -> physical bit 32. */
    m.put32(pd + 4 * 1, 0x00800000 | PS | P | RW | (1u << 13));
    CHECK(walk(legacy(pd, PSE), 0x00412345, &g, m) == GM_OK && g == 0x1'00812345ull);
    /* Without CR4.PSE the same PDE is a page-table pointer, and bit 13 is then an ordinary address bit:
     * the PT is at 0x802000, PT[0x12] -> 0x9000. */
    m.put32(0x802000 + 4 * 0x12, 0x9000 | P);
    CHECK(walk(legacy(pd, 0), 0x00412345, &g, m) == GM_OK && g == 0x9345);
}

void testPae()
{
    FakeMem m;
    /* gla 0x40201ABC: PDPT[1], PD[1], PT[1], offset 0xABC. */
    const uint64_t gla = 0x40201ABCull;
    const uint64_t pdpt = 0x1000, pd = 0x2000, pt = 0x3000;
    uint64_t g = 0;

    m.put64(pdpt + 8 * 1, pd | P);
    m.put64(pd + 8 * 1, pt | P | RW);
    m.put64(pt + 8 * 1, 0x9000 | P | RW | NX);            /* NX is not part of the address */
    CHECK(walk(legacy(pdpt, PAE), gla, &g, m) == GM_OK && g == 0x9ABC);

    /* CR3 bits 4:0 are not part of the PDPT address. */
    CHECK(walk(legacy(pdpt | 0x1F, PAE), gla, &g, m) == GM_OK && g == 0x9ABC);

    /* 2 MiB page at PD[1], with CR4.PSE clear (PAE always has them). */
    m.put64(pd + 8 * 1, 0x600000 | P | PS | RW);
    CHECK(walk(legacy(pdpt, PAE), gla, &g, m) == GM_OK && g == 0x601ABC);

    /* Not present in PDPT, PD, PT. */
    m.put64(pdpt + 8 * 1, 0);
    CHECK(walk(legacy(pdpt, PAE), gla, &g, m) == GM_NOT_PRESENT);
    m.put64(pdpt + 8 * 1, pd | P);
    m.put64(pd + 8 * 1, 0);
    CHECK(walk(legacy(pdpt, PAE), gla, &g, m) == GM_NOT_PRESENT);
    m.put64(pd + 8 * 1, pt | P);
    m.put64(pt + 8 * 1, 0);
    CHECK(walk(legacy(pdpt, PAE), gla, &g, m) == GM_NOT_PRESENT);
}

void testLongMode()
{
    FakeMem m;
    const uint64_t pml4 = 0x10000, pdpt = 0x11000, pd = 0x12000, pt = 0x13000;
    uint64_t g = 0;

    /* gla = PML4[256] PDPT[0] PD[1] PT[1] + 0xABC (a kernel-half address, so the top bits are all ones). */
    const uint64_t gla = glaLong(256, 0, 1, 1, 0xABC);
    CHECK(gla == 0xFFFF800000201ABCull);

    m.put64(pml4 + 8 * 256, pdpt | P | RW);
    m.put64(pdpt + 8 * 0, pd | P | RW);
    m.put64(pd + 8 * 1, pt | P | RW);
    m.put64(pt + 8 * 1, 0x20000 | P | RW | NX);
    CHECK(walk(longMode(pml4), gla, &g, m) == GM_OK && g == 0x20ABC);

    /* 2 MiB page at PD[1]. */
    m.put64(pd + 8 * 1, 0x400000 | P | RW | PS);
    CHECK(walk(longMode(pml4), gla, &g, m) == GM_OK && g == 0x401ABC);

    /* 1 GiB page at PDPT[0]: physical 0x40000000 + low 30 bits of the address. */
    m.put64(pdpt + 8 * 0, 0x40000000 | P | RW | PS);
    CHECK(walk(longMode(pml4), gla, &g, m) == GM_OK && g == 0x40201ABCull);

    /* A lower-half address in PML4[0] with a 4 KiB page. */
    m.put64(pml4 + 8 * 0, pdpt | P | RW);
    m.put64(pdpt + 8 * 0, pd | P | RW);
    m.put64(pd + 8 * 0, pt | P | RW);
    m.put64(pt + 8 * 0, 0x21000 | P | RW);
    CHECK(walk(longMode(pml4), glaLong(0, 0, 0, 0, 0x123), &g, m) == GM_OK && g == 0x21123);

    /* Not present at each level. */
    m.put64(pml4 + 8 * 256, 0);
    CHECK(walk(longMode(pml4), gla, &g, m) == GM_NOT_PRESENT);
    m.put64(pml4 + 8 * 256, pdpt | P);
    m.put64(pdpt + 8 * 0, 0);
    CHECK(walk(longMode(pml4), gla, &g, m) == GM_NOT_PRESENT);
    m.put64(pdpt + 8 * 0, pd | P);
    m.put64(pd + 8 * 1, 0);
    CHECK(walk(longMode(pml4), gla, &g, m) == GM_NOT_PRESENT);
    m.put64(pd + 8 * 1, pt | P);
    m.put64(pt + 8 * 1, 0);
    CHECK(walk(longMode(pml4), gla, &g, m) == GM_NOT_PRESENT);

    /* Non-canonical linear address. */
    CHECK(walk(longMode(pml4), 0x0000800000000000ull, &g, m) == GM_NOT_CANONICAL);
    /* Long mode needs CR4.PAE, and LMA with PAE clear is an illegal state. */
    Paging bad = longMode(pml4);
    bad.cr4 = 0;
    CHECK(walk(bad, gla, &g, m) == GM_BAD_STATE);
}

void testLa57()
{
    FakeMem m;
    uint64_t g = 0;
    Paging p = longMode(0x10000);
    p.cr4 |= LA57;
    CHECK(walk(p, 0x1000, &g, m) == GM_UNSUPPORTED);
    Paging q = legacy(0x1000, PSE | LA57);
    CHECK(walk(q, 0x1000, &g, m) == GM_UNSUPPORTED);
}

void testReadFailure()
{
    FakeMem m;
    uint64_t g = 0;
    /* The root table lies beyond the 16 MiB of guest memory. */
    CHECK(walk(longMode(0x2000000), 0x1000, &g, m) == GM_READ_FAILED);
    CHECK(walk(legacy(0x2000000), 0x1000, &g, m) == GM_READ_FAILED);
}

void testFetch()
{
    FakeMem m;
    uint8_t buf[16];

    /* Long mode: the instruction 0F 01 C1 starts at 0x20FFE and crosses into the page at 0x30000, which is not the
     * physical page after 0x20000. */
    const uint64_t pml4 = 0x10000, pdpt = 0x11000, pd = 0x12000, pt = 0x13000;
    m.put64(pml4 + 0, pdpt | P | RW);
    m.put64(pdpt + 0, pd | P | RW);
    m.put64(pd + 0, pt | P | RW);
    m.put64(pt + 8 * 0x1FE, 0x20000 | P | RW);            /* gla 0x1FE000 */
    m.put64(pt + 8 * 0x1FF, 0x30000 | P | RW);            /* gla 0x1FF000 */
    m.put(0x20FFE, 0x0F, 1);
    m.put(0x20FFF, 0x01, 1);
    m.put(0x30000, 0xC1, 1);
    m.put(0x30001, 0x99, 1);                              /* the byte after must not be read */
    CHECK(fetchBytes(longMode(pml4), 0x1FEFFEull, buf, 3, readFake, &m) == GM_OK);
    CHECK(buf[0] == 0x0F && buf[1] == 0x01 && buf[2] == 0xC1);
    /* Fetch of one byte, and of a whole aligned run within one page. */
    CHECK(fetchBytes(longMode(pml4), 0x1FEFFFull, buf, 1, readFake, &m) == GM_OK && buf[0] == 0x01);
    CHECK(fetchBytes(longMode(pml4), 0x1FEFFEull, buf, 0, readFake, &m) == GM_OK);
    /* The second page is not present: the whole fetch fails. */
    m.put64(pt + 8 * 0x1FF, 0);
    CHECK(fetchBytes(longMode(pml4), 0x1FEFFEull, buf, 3, readFake, &m) == GM_NOT_PRESENT);
    /* An unaligned start inside a mapped page works without touching the next one. */
    CHECK(fetchBytes(longMode(pml4), 0x1FEFFEull, buf, 2, readFake, &m) == GM_OK && buf[0] == 0x0F && buf[1] == 0x01);

    /* Paging off, 32-bit: bytes at 0x4FFF and 0x5000 are contiguous. */
    m.put(0x4FFF, 0xAA, 1);
    m.put(0x5000, 0xBB, 1);
    Paging off = {};
    CHECK(fetchBytes(off, 0x4FFF, buf, 2, readFake, &m) == GM_OK && buf[0] == 0xAA && buf[1] == 0xBB);
    CHECK(fetchBytes(off, 0x4FFF, nullptr, 2, readFake, &m) == GM_BAD_ARG);

    /* Legacy 4 KiB paging, crossing: linear 0x00403FFE -> PT[3] page 0x7000, linear 0x00404000 -> PT[4] page 0x2000. */
    const uint64_t dir = 0x1000, tab = 0x2000;
    m.put32(dir + 4 * 1, tab | P | RW);
    m.put32(tab + 4 * 3, 0x7000 | P | RW);
    m.put32(tab + 4 * 4, 0x2000 | P | RW);
    m.put(0x7FFE, 0x0F, 1);
    m.put(0x7FFF, 0x01, 1);
    m.put(0x2000, 0xC1, 1);
    CHECK(fetchBytes(legacy(dir), 0x00403FFE, buf, 3, readFake, &m) == GM_OK);
    CHECK(buf[0] == 0x0F && buf[1] == 0x01 && buf[2] == 0xC1);
}

} // namespace

int main()
{
    testPagingOff();
    testLegacy();
    testPae();
    testLongMode();
    testLa57();
    testReadFailure();
    testFetch();

    if (fails) {
        printf("guest_mem_test: %d failures\n", fails);
        return 1;
    }
    printf("guest_mem_test: OK\n");
    return 0;
}
