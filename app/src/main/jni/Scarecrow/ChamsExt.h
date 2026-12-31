#pragma once
#include <string>
#include <utility>
#include <vector>
#define CHAMS_LIB "/system/lib64/libGLESv2.so"

struct ChamsColor { float r, g, b, a; };

struct ChamsPatch {
    std::string pmtHex;
    uint64_t drawRva = 0;
};

namespace chams_detail {

inline std::string toHex(const void *data, size_t size) {
    static const char *d = "0123456789ABCDEF";
    const uint8_t *p = (const uint8_t *) data;
    std::string s;
    for (size_t i = 0; i < size; i++) { s += d[p[i] >> 4]; s += d[p[i] & 15]; }
    return s;
}


inline bool isStub(const uint32_t *w) {
    return w[0] == 0xD53BD050 && (w[1] & 0xFFC003FF) == 0xF9400210 &&
           (w[2] & 0xFF00001F) == 0xB4000010 && (w[3] & 0xFFC003FF) == 0xF9400210 &&
           w[4] == 0xD61F0200;
}


enum { F_GETINT, F_GETLOC, F_ISENABLED, F_DEPTHRANGE, F_ENABLE, F_DISABLE,
       F_BLENDFUNC, F_BLENDCOLOR, F_LINEWIDTH, F_COUNT };

// VISIBILITY_CHECK_SHADING
inline std::vector<uint8_t> buildpmtHex(const uint32_t *stub, const std::vector<uint32_t> &counts,
                                        const char *shader, const uint64_t *addr,
                                        ChamsColor wall, ChamsColor visible) {
    std::vector<uint32_t> c;
    std::vector<size_t> toCheck, toPlain;
    std::vector<std::pair<size_t, int>> lits;
    auto emit = [&](uint32_t op) { c.push_back(op); return c.size() - 1; };
    auto link = [&](size_t at, size_t to) { c[at] |= ((uint32_t) (to - at) & 0x7FFFF) << 5; };
    auto call = [&](int f) { lits.push_back({emit(0x58000008), f}); emit(0xD63F0100); };
    auto movw = [&](int rd, uint32_t v) {          // MOV Wd, #v
        emit(0x52800000 | ((v & 0xFFFF) << 5) | rd);
        if (v >> 16) emit(0x72A00000 | ((v >> 16) << 5) | rd);
    };
    auto fset = [&](int sd, float v) {             // MOV W9, bits; FMOV Sd, W9
        uint32_t bits;
        memcpy(&bits, &v, 4);
        movw(9, bits);
        emit(0x1E270120 | sd);
    };
    auto cap = [&](int f, uint32_t value) { movw(0, value); call(f); };
    auto blendFunc = [&](uint32_t src, uint32_t dst) { movw(0, src); movw(1, dst); call(F_BLENDFUNC); };
    auto blendColor = [&](ChamsColor k) { fset(0, k.r); fset(1, k.g); fset(2, k.b); fset(3, k.a); call(F_BLENDCOLOR); };
    auto depth = [&](float n, float f) { fset(0, n); fset(1, f); call(F_DEPTHRANGE); };
    auto draw = [&](uint32_t mode) {
        movw(0, mode);
        emit(0xB9401BE1);                          // LDR W1, [SP,#24]  (count)
        emit(0xA9420FE2);                          // LDP X2, X3, [SP,#32]
        emit(0xD63F0260);                          // BLR X19
    };

    emit(stub[0]);
    emit(stub[1]);
    size_t cbz = emit(0xB4000010);                 // CBZ X16, out
    emit(stub[3]);
    size_t noMode = emit(0x34000000);              // CBZ W0, tail

    for (uint32_t n : counts) {
        if (n < 4096) {
            emit(0x7100003F | (n << 10));          // CMP W1, #n
        } else {
            movw(9, n);
            emit(0x6B09003F);                      // CMP W1, W9
        }
        toCheck.push_back(emit(0x54000000));       // B.EQ check
    }
    if (counts.empty()) toCheck.push_back(emit(0x5400000E));  // Все counts
    size_t tail = emit(0xD61F0200);                // BR X16

    size_t check = c.size();
    emit(0xA9BC7BFD); emit(0x910003FD);            // пролог
    emit(0xA90107E0); emit(0xA9020FE2);            // x0-x3
    emit(0xF9001BF3); emit(0xAA1003F3);            // сохранить x19; x19 = настоящий glDrawElements
    emit(0xB9003BFF);

    movw(0, 0x8B8D); emit(0x9100E3E1); call(F_GETINT);   // GL_CURRENT_PROGRAM
    emit(0xB9403BE0);
    size_t adr = emit(0x10000001);                       // ADR X1, shader
    call(F_GETLOC);
    emit(0x3100041F); toPlain.push_back(emit(0x54000000));
    cap(F_ISENABLED, 0x0BE2);                            // GL_BLEND
    emit(0x72001C1F); toPlain.push_back(emit(0x54000001));
    cap(F_ISENABLED, 0x0B71);                            // GL_DEPTH_TEST
    emit(0x72001C1F); toPlain.push_back(emit(0x54000000));

    cap(F_ENABLE, 0x0BE2);                               // GL_BLEND
    cap(F_DISABLE, 0x0B71);                              // GL_DEPTH_TEST
    blendFunc(1, 0x8001);                                // ONE, CONSTANT_COLOR
    blendColor(wall);
    draw(4);                                             // за стеной

    cap(F_ENABLE, 0x0B71);
    depth(0.5f, 1.f);
    blendColor(visible);
    draw(4);                                             // видимая часть
    cap(F_DISABLE, 0x0BE2);

    blendFunc(0x0302, 0x0303);                           // вернуть состояние
    blendColor({0.f, 0.f, 0.f, 1.f});
    depth(0.5f, 1.f);
    emit(0xF9401BF3); emit(0xA8C47BFD);                  // x19, x29, x30, sp
    size_t out = emit(0xD65F03C0);                       // RET

    size_t plain = c.size();
    emit(0xA94107E0); emit(0xA9420FE2); emit(0xAA1303F0);
    emit(0xF9401BF3); emit(0xA8C47BFD); emit(0xD61F0200);

    link(cbz, out);
    link(noMode, tail);
    for (size_t i : toCheck) link(i, check);
    for (size_t i : toPlain) link(i, plain);

    size_t nameOff = c.size() * 4;
    size_t len = strlen(shader) + 1;
    size_t table = (nameOff + len + 7) & ~(size_t) 7;

    uint32_t rel = (uint32_t) (nameOff - adr * 4);
    c[adr] |= ((rel & 3) << 29) | (((rel >> 2) & 0x7FFFF) << 5);
    for (auto &l : lits) link(l.first, table / 4 + l.second * 2);

    std::vector<uint8_t> bytes(table + F_COUNT * sizeof(uint64_t), 0);
    memcpy(bytes.data(), c.data(), nameOff);
    memcpy(bytes.data() + nameOff, shader, len);
    memcpy(bytes.data() + table, addr, F_COUNT * sizeof(uint64_t));
    return bytes;
}

}

inline bool GenerateChams(const char *pkg, const std::vector<uint32_t> &counts,
                          const char *shader, ChamsPatch &out,
                          ChamsColor wall = {1.f, 0.f, 0.f, 1.f},
                          ChamsColor visible = {0.f, 1.f, 0.f, 1.f},
                          const char *caveName = "glDebugMessageCallback") {
    using namespace chams_detail;
    static const char *FUNCS[F_COUNT] = {"glGetIntegerv", "glGetUniformLocation", "glIsEnabled",
                                         "glDepthRangef", "glEnable", "glDisable",
                                         "glBlendFunc", "glBlendColor", "glLineWidth"};
    int pid = getPID(pkg);
    if (!pid) return false;

    SymbolTarget found[MAX_FOUND_MODULES];
    uint64_t addr[F_COUNT];
    for (int i = 0; i < F_COUNT; i++) {
        if (!findSymbolTargets(pid, FUNCS[i], CHAMS_LIB, found)) return false;
        addr[i] = found[0].base + found[0].rva;
    }
    if (!findSymbolTargets(pid, caveName, CHAMS_LIB, found)) return false;
    uint64_t cave = found[0].base + found[0].rva;
    if (!findSymbolTargets(pid, "glDrawElements", CHAMS_LIB, found)) return false;
    uint64_t drawAddr = found[0].base + found[0].rva;
    
    uint32_t stub[5];
    int mem = openMem(pid, O_RDONLY);
    if (mem == -1) return false;
    bool ok = readExact(mem, stub, sizeof(stub), drawAddr) && isStub(stub);
    close(mem);
    if (!ok) return false;

    std::vector<uint8_t> bytes = buildpmtHex(stub, counts, shader, addr, wall, visible);
    for (int i = 0; i < F_COUNT; i++)
        if (addr[i] >= cave && addr[i] < cave + bytes.size()) return false;
    if (drawAddr >= cave && drawAddr < cave + bytes.size()) return false;

    out.pmtHex = toHex(bytes.data(), bytes.size());
    out.drawRva = found[0].rva;
    return true;
}

static uint64_t findCave(int pid, size_t need) {
    int fd = open(CHAMS_LIB, O_RDONLY);
    if (fd < 0) return 0;
    Elf64_Ehdr h; Elf64_Phdr p; uint64_t end = 0;
    if (pread(fd, &h, sizeof(h), 0) == sizeof(h))
        for (int i = 0; i < h.e_phnum; i++)
            if (pread(fd, &p, sizeof(p), h.e_phoff + i * sizeof(p)) == sizeof(p) &&
                p.p_type == PT_LOAD && (p.p_flags & PF_X))
                end = p.p_vaddr + p.p_memsz;
    close(fd);

    uint64_t page = sysconf(_SC_PAGESIZE);
    uint64_t start = (end + 15) & ~15ULL;
    if (!end || ((end + page - 1) & ~(page - 1)) < start + need) return 0;

    SymbolTarget found[MAX_FOUND_MODULES];
    if (!findSymbolTargets(pid, "glDrawElements", CHAMS_LIB, found)) return 0;
    std::vector<uint8_t> buf(need);
    int mem = openMem(pid, O_RDONLY);
    if (mem == -1) return 0;
    bool ok = readExact(mem, buf.data(), need, found[0].base + start);
    close(mem);
    for (uint8_t b : buf) ok = ok && b == 0;
    return ok ? start : 0;
}

