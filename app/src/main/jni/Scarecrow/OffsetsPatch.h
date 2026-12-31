#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>
#include <ctype.h>
#include <sys/utsname.h>
#include <errno.h>
#include <stdbool.h>
#include <signal.h>
#include <stdint.h>
#include <elf.h>
#include <keystone.h>


typedef const char* PACKAGENAME4patch;

static int mem_handle = -1;

#define MAX_FOUND_MODULES 16

typedef struct BackupNode {
    long address;
    unsigned char *original_bytes;
    size_t size;
    struct BackupNode *next;
} BackupNode;

static BackupNode *backup_list = NULL;

static int charToHexValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

int getPID(PACKAGENAME4patch PackageName) {
    DIR *dir = opendir("/proc");
    if (dir == NULL) return 0;

    struct dirent *ptr = NULL;
    int found_pid = 0;

    while ((ptr = readdir(dir)) != NULL) {
        if (ptr->d_type == DT_DIR && strspn(ptr->d_name, "0123456789") == strlen(ptr->d_name)) {
            char filepath[256];
            char filetext[256] = {0};

            snprintf(filepath, sizeof(filepath), "/proc/%s/cmdline", ptr->d_name);

            FILE *fp = fopen(filepath, "r");
            if (fp != NULL) {
                if (fgets(filetext, sizeof(filetext) - 1, fp) != NULL) {
                    if (strcmp(filetext, PackageName) == 0) {
                        found_pid = atoi(ptr->d_name);
                        fclose(fp);
                        break;
                    }
                }
                fclose(fp);
            }
        }
    }

    closedir(dir);
    return found_pid;
}

static bool parseOffset(const char *s, long *out) {
    if (!s || !out) return false;
    while (isspace((unsigned char)*s)) s++;
    bool neg = false;
    if (*s == '-') { neg = true; s++; }
    else if (*s == '+') s++;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
    if (!isxdigit((unsigned char)*s)) return false;

    char *end = NULL;
    errno = 0;
    unsigned long v = strtoul(s, &end, 16);
    if (errno != 0) return false;
    while (*end == 'h' || *end == 'H' || isspace((unsigned char)*end)) end++;
    if (*end != '\0') return false;

    *out = neg ? -(long)v : (long)v;
    return true;
}

bool parseModifier(const char* str, long* out_value) {
    if (!str || !out_value) return false;
    char* endptr;
    *out_value = strtol(str, &endptr, 10);
    return endptr != str;
}

static int elfLoadBias(int memfd, unsigned long map_start, long *bias_out) {
    Elf64_Ehdr eh;
    if (pread64(memfd, &eh, sizeof(eh), (off64_t)map_start) != (ssize_t)sizeof(eh)) return -1;
    if (memcmp(eh.e_ident, ELFMAG, SELFMAG) != 0) return 0;
    if (eh.e_ident[EI_CLASS] != ELFCLASS64) { *bias_out = (long)map_start; return 1; }
    if (eh.e_phentsize != sizeof(Elf64_Phdr) || eh.e_phnum == 0 || eh.e_phnum > 64) return -1;

    Elf64_Phdr ph[64];
    size_t ph_bytes = (size_t)eh.e_phnum * sizeof(Elf64_Phdr);
    if (pread64(memfd, ph, ph_bytes, (off64_t)(map_start + eh.e_phoff)) != (ssize_t)ph_bytes) return -1;

    for (int i = 0; i < eh.e_phnum; i++) {
        if (ph[i].p_type == PT_LOAD) {
            *bias_out = (long)map_start - (long)(ph[i].p_vaddr - ph[i].p_offset);
            return 1;
        }
    }
    return -1;
}

int getSharedLibMulti(int pid, const char *module_name, long *addrs_out, char *module_path_out, size_t path_out_size) {
    FILE *fp;
    char filepath[64];
    char buff[512];
    int count = 0;

    if (!module_name || !*module_name) return 0;

    snprintf(filepath, sizeof(filepath), "/proc/%d/maps", pid);
    fp = fopen(filepath, "r");
    if (!fp) return 0;

    snprintf(filepath, sizeof(filepath), "/proc/%d/mem", pid);
    int memfd = open(filepath, O_RDONLY);

    bool name_has_slash = strchr(module_name, '/') != NULL;

    while (fgets(buff, sizeof(buff), fp)) {
        if (strstr(buff, module_name) == NULL) continue;

        unsigned long start = 0, file_offset = 0;
        char perms[8] = {0};
        if (sscanf(buff, "%lx-%*lx %7s %lx", &start, perms, &file_offset) != 3) continue;
        if (file_offset != 0) continue;

        char *path_start = strchr(buff, '/');
        if (!path_start) continue;
        char *path_end = path_start + strlen(path_start) - 1;
        while (path_end > path_start && isspace((unsigned char)*path_end)) *path_end-- = '\0';

        if (!name_has_slash) {
            const char *base = strrchr(path_start, '/');
            base = base ? base + 1 : path_start;
            if (strstr(base, module_name) == NULL) continue;
        }

        long base_addr = (long)start;
        if (memfd != -1) {
            long bias = 0;
            int r = elfLoadBias(memfd, start, &bias);
            if (r == 0) continue;
            if (r == 1) base_addr = bias;
        }

        bool already_exists = false;
        for (int i = 0; i < count; i++) {
            if (addrs_out[i] == base_addr) { already_exists = true; break; }
        }
        if (already_exists || count >= MAX_FOUND_MODULES) continue;

        addrs_out[count] = base_addr;
        if (count == 0 && module_path_out && path_out_size > 0) {
            strncpy(module_path_out, path_start, path_out_size - 1);
            module_path_out[path_out_size - 1] = '\0';
        }
        count++;
    }

    if (memfd != -1) close(memfd);
    fclose(fp);
    return count;
}

int WriteBaseHex(long int addr, const unsigned char *bytes, size_t size) {
    if (mem_handle == -1) return -1;
    if (pwrite64(mem_handle, bytes, size, addr) != size) return -1;
    return 0;
}

static int openMem(int pid, int flags) {
    char path[64];
    snprintf(path, sizeof(path), "/proc/%d/mem", pid);
    return open(path, flags);
}

static bool restoreAt(long address) {
    for (BackupNode *node = backup_list; node; node = node->next) {
        if (node->address == address)
            return WriteBaseHex(address, node->original_bytes, node->size) == 0;
    }
    return false;
}

static bool encodeBranch(long distance, unsigned char out[4]) {
    if (distance % 4 != 0 || distance >= 0x8000000L || distance < -0x8000000L) return false;
    uint32_t instruction = 0x14000000u | ((uint32_t)(distance / 4) & 0x3FFFFFFu);
    memcpy(out, &instruction, 4);
    return true;
}

static bool memoryBackup(int fd, long target_address, size_t patch_size) {
    if (fd == -1) return false;
    BackupNode *node = backup_list;
    while (node && node->address != target_address) node = node->next;
    if (node && node->size >= patch_size) return true;

    size_t have = node ? node->size : 0;
    unsigned char *buf = (unsigned char *)malloc(patch_size);
    if (!buf) return false;
    if (pread64(fd, buf + have, patch_size - have, target_address + have) != (ssize_t)(patch_size - have)) {
        free(buf);
        return false;
    }

    if (node) {
        memcpy(buf, node->original_bytes, have);
        free(node->original_bytes);
    } else {
        node = (BackupNode *)malloc(sizeof(BackupNode));
        if (!node) { free(buf); return false; }
        node->address = target_address;
        node->next = backup_list;
        backup_list = node;
    }
    node->original_bytes = buf;
    node->size = patch_size;
    return true;
}

int readBytesFromLib(const char *filepath, long offset, unsigned char *output, size_t size) {
    int fd = open(filepath, O_RDONLY);
    if (fd == -1) return -1;
    if (pread64(fd, output, size, offset) != size) {
        close(fd);
        return -1;
    }

    close(fd);
    return 0;
}

static int parseRawHex(const char *s, unsigned char **out) {
    unsigned char *bytes = (unsigned char *)malloc(strlen(s) / 2 + 1);
    if (!bytes) return -1;

    size_t n = 0;
    for (; *s; s++) {
        if (isspace((unsigned char)*s)) continue;
        int v = charToHexValue(*s);
        if (v < 0) { free(bytes); return -1; }
        if (n % 2 == 0) bytes[n / 2] = (unsigned char)(v << 4);
        else bytes[n / 2] |= (unsigned char)v;
        n++;
    }
    if (n == 0 || n % 2 != 0) { free(bytes); return -1; }

    *out = bytes;
    return (int)(n / 2);
}

static int assembleArm64(const char *text, uint64_t address, unsigned char **out) {
    ks_engine *ks = NULL;
    ks_err err = ks_open(KS_ARCH_ARM64, KS_MODE_LITTLE_ENDIAN, &ks);
    if (err != KS_ERR_OK) {
        return -1;
    }

    unsigned char *code = NULL;
    size_t size = 0, count = 0;
    int result = -1;

    if (ks_asm(ks, text, address, &code, &size, &count) != 0) {
    } else if (size == 0) {
    } else if ((*out = (unsigned char *)malloc(size)) != NULL) {
        memcpy(*out, code, size);
        result = (int)size;
    }

    if (code) ks_free(code);
    ks_close(ks);
    return result;
}

static int buildPatchBytes(const char *input, uint64_t address, unsigned char **out) {
    *out = NULL;
    if (!input) return -1;

    const char *p = input;
    while (isspace((unsigned char)*p)) p++;

    if (*p == 'h' || *p == 'H') {
        int size = parseRawHex(p + 1, out);
        if (size > 0) return size;
        if (isspace((unsigned char)p[1])) {
            return -1;
        }
    }
    return assembleArm64(p, address, out);
}

typedef struct PatternHit {
    int pid;
    char *key;
    long address;
    struct PatternHit *next;
} PatternHit;

static PatternHit *pattern_hits = NULL;

typedef struct AddrList {
    long *items;
    size_t count, cap;
} AddrList;

static bool addrListAdd(AddrList *list, long address) {
    for (size_t i = 0; i < list->count; i++) {
        if (list->items[i] == address) return true;
    }
    if (list->count == list->cap) {
        size_t cap = list->cap ? list->cap * 2 : 16;
        long *items = (long *)realloc(list->items, cap * sizeof(long));
        if (!items) return false;
        list->items = items;
        list->cap = cap;
    }
    list->items[list->count++] = address;
    return true;
}

static bool isPatternInput(const char *s) {
    if (!s) return false;
    while (isspace((unsigned char)*s)) s++;
    if (*s == 'h' || *s == 'H') return true;
    long tmp;
    return !parseOffset(s, &tmp);
}

static int parsePattern(const char *s, unsigned char **value_out, unsigned char **mask_out) {
    while (isspace((unsigned char)*s)) s++;
    if (*s == 'h' || *s == 'H') s++;

    size_t max = strlen(s) + 1;
    unsigned char *value = (unsigned char *)malloc(max);
    unsigned char *mask = (unsigned char *)malloc(max);
    size_t n = 0;
    bool has_fixed = false;
    if (!value || !mask) goto fail;

    while (*s) {
        if (isspace((unsigned char)*s)) { s++; continue; }

        char pair[2] = { s[0], s[1] };
        if (pair[0] == '?' && (pair[1] == '\0' || isspace((unsigned char)pair[1]))) {
            pair[1] = '?';
            s += 1;
        } else {
            if (pair[1] == '\0') goto fail;
            s += 2;
        }

        unsigned char v = 0, m = 0;
        for (int i = 0; i < 2; i++) {
            v <<= 4;
            m <<= 4;
            if (pair[i] == '?') continue;
            int d = charToHexValue(pair[i]);
            if (d < 0) goto fail;
            v |= (unsigned char)d;
            m |= 0x0F;
        }
        value[n] = v;
        mask[n] = m;
        n++;
        if (m) has_fixed = true;
    }
    if (!has_fixed) goto fail;

    *value_out = value;
    *mask_out = mask;
    return (int)n;

fail:
    free(value);
    free(mask);
    return -1;
}

static bool mapMatchesModule(const char *line, const char *module_name) {
    const char *path = strchr(line, '/');
    if (!path) return false;
    if (strchr(module_name, '/')) return strstr(path, module_name) != NULL;
    const char *base = strrchr(path, '/');
    return strstr(base + 1, module_name) != NULL;
}

#define SCAN_CHUNK (1024 * 1024)

static void scanRange(int fd, unsigned long start, unsigned long end,
                      const unsigned char *value, const unsigned char *mask, size_t len,
                      unsigned char *buf, AddrList *found) {
    size_t anchor = len;
    for (size_t i = 0; i < len; i++) {
        if (mask[i] != 0xFF) continue;
        if (anchor == len) anchor = i;
        if (value[i] != 0x00 && value[i] != 0xFF) { anchor = i; break; }
    }

    size_t keep = 0;
    unsigned long pos = start;
    while (pos < end) {
        size_t want = end - pos < SCAN_CHUNK ? end - pos : SCAN_CHUNK;
        ssize_t got = pread64(fd, buf + keep, want, (off64_t)pos);
        if (got <= 0) {
            keep = 0;
            pos = (pos + 4096) & ~4095UL;
            continue;
        }

        size_t total = keep + (size_t)got;
        unsigned long buf_addr = pos - keep;

        for (size_t i = 0; i + len <= total; i++) {
            if (anchor < len) {
                const unsigned char *hit = (const unsigned char *)memchr(
                    buf + i + anchor, value[anchor], total - len - i + 1);
                if (!hit) break;
                i = (size_t)(hit - buf) - anchor;
            }
            size_t j = 0;
            while (j < len && (buf[i + j] & mask[j]) == value[j]) j++;
            if (j == len) addrListAdd(found, (long)(buf_addr + i));
        }
        keep = total < len - 1 ? total : len - 1;
        memmove(buf, buf + total - keep, keep);
        pos += (unsigned long)got;
    }
}

static void scanModule(int pid, int fd, const char *module_name,
                       const unsigned char *value, const unsigned char *mask, size_t len,
                       AddrList *found) {
    char path[64];
    snprintf(path, sizeof(path), "/proc/%d/maps", pid);
    FILE *fp = fopen(path, "r");
    if (!fp) return;

    unsigned char *buf = (unsigned char *)malloc(SCAN_CHUNK + len);
    if (!buf) { fclose(fp); return; }

    char line[512];
    unsigned long range_start = 0, range_end = 0;
    while (fgets(line, sizeof(line), fp)) {
        unsigned long start = 0, end = 0;
        char perms[8] = {0};
        if (sscanf(line, "%lx-%lx %7s", &start, &end, perms) != 3) continue;
        if (perms[0] != 'r' || !mapMatchesModule(line, module_name)) continue;

        if (range_end == start) {
            range_end = end;
            continue;
        }
        if (range_end) scanRange(fd, range_start, range_end, value, mask, len, buf, found);
        range_start = start;
        range_end = end;
    }
    if (range_end) scanRange(fd, range_start, range_end, value, mask, len, buf, found);

    free(buf);
    fclose(fp);
}

static char *makePatternKey(const char *pattern, long modifier, const char *moduleName) {
    size_t size = strlen(pattern) + strlen(moduleName) + 32;
    char *key = (char *)malloc(size);
    if (key) snprintf(key, size, "%s|%ld|%s", moduleName, modifier, pattern);
    return key;
}

static void rememberHit(int pid, const char *key, long address) {
    for (PatternHit *h = pattern_hits; h; h = h->next) {
        if (h->pid == pid && h->address == address && strcmp(h->key, key) == 0) return;
    }
    PatternHit *h = (PatternHit *)malloc(sizeof(PatternHit));
    if (!h) return;
    h->key = strdup(key);
    if (!h->key) { free(h); return; }
    h->pid = pid;
    h->address = address;
    h->next = pattern_hits;
    pattern_hits = h;
}

static int patternPatch(int pid, const char *pattern, const char *patchStr, long modifier, const char *moduleName) {
    long module_bases[MAX_FOUND_MODULES];
    int modules_count = getSharedLibMulti(pid, moduleName, module_bases, NULL, 0);
    if (modules_count == 0) return -1;

    unsigned char *value = NULL, *mask = NULL;
    int len = parsePattern(pattern, &value, &mask);
    if (len <= 0) return -1;

    char *key = makePatternKey(pattern, modifier, moduleName);
    mem_handle = key ? openMem(pid, O_RDWR) : -1;
    if (mem_handle == -1) {
        free(value);
        free(mask);
        free(key);
        return -1;
    }

    AddrList targets = { NULL, 0, 0 };

    for (PatternHit *h = pattern_hits; h; h = h->next) {
        if (h->pid == pid && strcmp(h->key, key) == 0) addrListAdd(&targets, h->address);
    }

    AddrList found = { NULL, 0, 0 };
    scanModule(pid, mem_handle, moduleName, value, mask, (size_t)len, &found);
    for (size_t i = 0; i < found.count; i++) {
        addrListAdd(&targets, found.items[i] + modifier);
    }

    int result = -1;
    kill(pid, SIGSTOP);
    for (size_t i = 0; i < targets.count; i++) {
        long target = targets.items[i];

        long base = 0;
        for (int m = 0; m < modules_count; m++) {
            if (module_bases[m] <= target && module_bases[m] > base) base = module_bases[m];
        }

        unsigned char *patch_bytes = NULL;
        int patch_size = buildPatchBytes(patchStr, (uint64_t)(target - base), &patch_bytes);
        if (patch_size <= 0) continue;

        if (memoryBackup(mem_handle, target, patch_size) &&
            WriteBaseHex(target, patch_bytes, patch_size) == 0) {
            rememberHit(pid, key, target);
            result = 0;
        }
        free(patch_bytes);
    }
    kill(pid, SIGCONT);

    close(mem_handle);
    mem_handle = -1;
    free(found.items);
    free(targets.items);
    free(value);
    free(mask);
    free(key);
    return result;
}

static int patternRestore(int pid, const char *pattern, long modifier, const char *moduleName) {
    char *key = makePatternKey(pattern, modifier, moduleName);
    if (!key) return -1;

    mem_handle = openMem(pid, O_RDWR);
    if (mem_handle == -1) { free(key); return -1; }

    int result = -1;
    kill(pid, SIGSTOP);
    for (PatternHit *h = pattern_hits; h; h = h->next) {
        if (h->pid != pid || strcmp(h->key, key) != 0) continue;
        if (restoreAt(h->address)) result = 0;
    }
    kill(pid, SIGCONT);

    close(mem_handle);
    mem_handle = -1;
    free(key);
    return result;
}

int hexPatch(PACKAGENAME4patch packageName, const char *offsetHex, const char *patchStr, const char *offsetModifierStr, const char *moduleName) {
    int pid = getPID(packageName);
    if (pid == 0) return -1;

    long offset = 0, modifier = 0;
    if (!parseModifier(offsetModifierStr, &modifier)) return -1;
    if (isPatternInput(offsetHex)) {
        return patternPatch(pid, offsetHex, patchStr, modifier, moduleName);
    }
    if (!parseOffset(offsetHex, &offset)) return -1;
    offset += modifier;

    unsigned char *patch_bytes = NULL;
    int patch_size = buildPatchBytes(patchStr, (uint64_t)offset, &patch_bytes);
    if (patch_size <= 0) return -1;

    long module_bases[MAX_FOUND_MODULES];
    int modules_count = getSharedLibMulti(pid, moduleName, module_bases, NULL, 0);
    if (modules_count == 0) {
        free(patch_bytes);
        return -1;
    }

    mem_handle = openMem(pid, O_RDWR);
    if (mem_handle == -1) {
        free(patch_bytes);
        return -1;
    }

    int result = -1;
    kill(pid, SIGSTOP);
    for (int i = 0; i < modules_count; i++) {
        long target_address = module_bases[i] + offset;
        if (memoryBackup(mem_handle, target_address, patch_size) &&
            WriteBaseHex(target_address, patch_bytes, patch_size) == 0) {
            result = 0;
        }
    }
    kill(pid, SIGCONT);

    free(patch_bytes);
    close(mem_handle);
    mem_handle = -1;
    return result;
}

int resPatch(PACKAGENAME4patch packageName, const char *offsetHex, const char *offsetModifierStr, const char *moduleName) {
    int pid = getPID(packageName);
    if (pid == 0) return -1;

    long module_bases[MAX_FOUND_MODULES];
    int modules_count = getSharedLibMulti(pid, moduleName, module_bases, NULL, 0);
    if (modules_count == 0) return -1;

    long offset = 0, modifier = 0;
    if (!parseModifier(offsetModifierStr, &modifier)) return -1;
    if (isPatternInput(offsetHex)) {
        return patternRestore(pid, offsetHex, modifier, moduleName);
    }
    if (!parseOffset(offsetHex, &offset)) return -1;
    offset += modifier;

    mem_handle = openMem(pid, O_RDWR);
    if (mem_handle == -1) return -1;

    int result = -1;
    for (int i = 0; i < modules_count; i++) {
        if (restoreAt(module_bases[i] + offset)) result = 0;
    }

    close(mem_handle);
    mem_handle = -1;
    return result;
}

int hookMethod(PACKAGENAME4patch packageName, const char *offset1Hex, const char *offset2Hex, const char *moduleName) {
    int pid = getPID(packageName);
    if (pid == 0) return -1;

    char temp_path[256];
    long module_bases[MAX_FOUND_MODULES];
    int modules_count = getSharedLibMulti(pid, moduleName, module_bases, temp_path, sizeof(temp_path));
    if (modules_count == 0) return -1;

    long offset1 = 0, offset2 = 0;
    if (!parseOffset(offset1Hex, &offset1) || !parseOffset(offset2Hex, &offset2)) return -1;

    unsigned char patch_bytes[4];
    if (!encodeBranch(offset2 - offset1, patch_bytes)) return -1;

    mem_handle = openMem(pid, O_RDWR);
    if (mem_handle == -1) return -1;

    int result = -1;
    for (int i = 0; i < modules_count; i++) {
        long target_address = module_bases[i] + offset1;
        memoryBackup(mem_handle, target_address, 4);

        if (WriteBaseHex(target_address, patch_bytes, 4) == 0) {
            result = 0;
        }
    }

    close(mem_handle);
    mem_handle = -1;
    return result;
}

static int buildMovW1(unsigned int v, unsigned int *out) {
    unsigned int lo = v & 0xFFFF, hi = v >> 16;
    if (hi == 0)      { out[0] = 0x52800001 | (lo << 5); return 1; }
    if (lo == 0)      { out[0] = 0x52A00001 | (hi << 5); return 1; }
    if (hi == 0xFFFF) { out[0] = 0x12800001 | ((~lo & 0xFFFF) << 5); return 1; }
    out[0] = 0x52800001 | (lo << 5);
    out[1] = 0x72A00001 | (hi << 5);
    return 2;
}

int hookField(PACKAGENAME4patch packageName, const char *offsetHex, const char *valStr, const char *offset2Hex, const char *moduleName) {
    int pid = getPID(packageName);
    if (pid == 0) return -1;

    char temp_path[256];
    long module_bases[MAX_FOUND_MODULES];
    int modules_count = getSharedLibMulti(pid, moduleName, module_bases, temp_path, sizeof(temp_path));
    if (modules_count == 0) return -1;

    long offset = 0, offset2 = 0;
    if (!parseOffset(offsetHex, &offset) || !parseOffset(offset2Hex, &offset2)) return -1;
    if (offset2 < 0 || offset2 > 0x3FFC || offset2 % 4 != 0) return -1;
    unsigned int final_value_raw = 0;
    if (strchr(valStr, '.') != NULL) {
        float f_val = strtof(valStr, NULL);
        memcpy(&final_value_raw, &f_val, sizeof(float));
    } else {
        long i_val = strtol(valStr, NULL, 0);
        final_value_raw = (unsigned int)i_val;
    }
    unsigned int code[4];
    int n = buildMovW1(final_value_raw, code);
    code[n++] = 0xB9000001 | (((unsigned int)offset2 / 4) << 10);
    code[n++] = 0xD65F03C0;
    size_t patch_size = (size_t)n * 4;

    unsigned char patch_bytes[16];
    memcpy(patch_bytes, code, patch_size);

    mem_handle = openMem(pid, O_RDWR);
    if (mem_handle == -1) return -1;

    int result = -1;

    kill(pid, SIGSTOP);
    for (int i = 0; i < modules_count; i++) {
        long target_address = module_bases[i] + offset;

        memoryBackup(mem_handle, target_address, patch_size);

        if (WriteBaseHex(target_address, patch_bytes, patch_size) == 0) {
            result = 0;
        }
    }
    kill(pid, SIGCONT);

    close(mem_handle);
    mem_handle = -1;
    return result;
}


typedef struct SymbolTarget {
    long base;
    long rva;
} SymbolTarget;

static bool readExact(int fd, void *buf, size_t size, uint64_t offset) {
    return pread64(fd, buf, size, (off64_t)offset) == (ssize_t)size;
}

static bool elfFindSymbol(const char *path, const char *name, long *rva_out) {
    int fd = open(path, O_RDONLY);
    if (fd == -1) return false;

    bool ok = false;
    Elf64_Shdr *sh = NULL;
    size_t name_len = strlen(name) + 1;
    char *cur = (char *)malloc(name_len);
    Elf64_Ehdr eh;

    if (!cur || !readExact(fd, &eh, sizeof(eh), 0)) goto done;
    if (memcmp(eh.e_ident, ELFMAG, SELFMAG) != 0 || eh.e_ident[EI_CLASS] != ELFCLASS64) goto done;
    if (eh.e_shentsize != sizeof(Elf64_Shdr) || eh.e_shnum == 0) goto done;

    sh = (Elf64_Shdr *)malloc((size_t)eh.e_shnum * sizeof(Elf64_Shdr));
    if (!sh || !readExact(fd, sh, (size_t)eh.e_shnum * sizeof(Elf64_Shdr), eh.e_shoff)) goto done;

    for (int i = 0; i < eh.e_shnum && !ok; i++) {
        if (sh[i].sh_type != SHT_DYNSYM && sh[i].sh_type != SHT_SYMTAB) continue;
        if (sh[i].sh_entsize != sizeof(Elf64_Sym) || sh[i].sh_link >= eh.e_shnum) continue;

        const Elf64_Shdr *str = &sh[sh[i].sh_link];
        size_t count = sh[i].sh_size / sizeof(Elf64_Sym);

        for (size_t j = 0; j < count; j++) {
            Elf64_Sym sym;
            if (!readExact(fd, &sym, sizeof(sym), sh[i].sh_offset + j * sizeof(sym))) break;
            if (sym.st_shndx == SHN_UNDEF || sym.st_value == 0) continue;
            if (ELF64_ST_TYPE(sym.st_info) != STT_FUNC) continue;
            if (sym.st_name + name_len > str->sh_size) continue;
            if (!readExact(fd, cur, name_len, str->sh_offset + sym.st_name)) continue;
            if (memcmp(cur, name, name_len) != 0) continue;

            *rva_out = (long)sym.st_value;
            ok = true;
            break;
        }
    }

done:
    free(sh);
    free(cur);
    close(fd);
    return ok;
}

static int findSymbolTargets(int pid, const char *funcName, const char *moduleName, SymbolTarget *out) {
    if (!funcName || !*funcName || !moduleName || !*moduleName) return 0;

    char path[64];
    snprintf(path, sizeof(path), "/proc/%d/maps", pid);
    FILE *fp = fopen(path, "r");
    if (!fp) return 0;

    snprintf(path, sizeof(path), "/proc/%d/mem", pid);
    int memfd = open(path, O_RDONLY);
    if (memfd == -1) { fclose(fp); return 0; }

    int count = 0;
    char line[512];
    while (count < MAX_FOUND_MODULES && fgets(line, sizeof(line), fp)) {
        unsigned long start = 0, file_offset = 0;
        char perms[8] = {0};
        if (sscanf(line, "%lx-%*lx %7s %lx", &start, perms, &file_offset) != 3) continue;
        if (file_offset != 0 || !mapMatchesModule(line, moduleName)) continue;

        line[strcspn(line, "\n")] = '\0';

        long base = 0, rva = 0;
        if (elfLoadBias(memfd, start, &base) != 1) continue;

        bool exists = false;
        for (int i = 0; i < count; i++) {
            if (out[i].base == base) exists = true;
        }
        if (exists) continue;

        char file_path[600];
        snprintf(file_path, sizeof(file_path), "/proc/%d/root%s", pid, strchr(line, '/'));
        if (!elfFindSymbol(file_path, funcName, &rva)) continue;

        out[count].base = base;
        out[count].rva = rva;
        count++;
    }

    close(memfd);
    fclose(fp);
    return count;
}

int hexPatchByName(PACKAGENAME4patch packageName, const char *funcName, const char *patchStr, const char *offsetModifierStr, const char *moduleName) {
    int pid = getPID(packageName);
    if (pid == 0) return -1;

    long modifier = 0;
    if (!parseModifier(offsetModifierStr, &modifier)) return -1;

    SymbolTarget targets[MAX_FOUND_MODULES];
    int count = findSymbolTargets(pid, funcName, moduleName, targets);
    if (count == 0) return -1;

    mem_handle = openMem(pid, O_RDWR);
    if (mem_handle == -1) return -1;

    int result = -1;
    kill(pid, SIGSTOP);
    for (int i = 0; i < count; i++) {
        long offset = targets[i].rva + modifier;
        unsigned char *patch_bytes = NULL;
        int patch_size = buildPatchBytes(patchStr, (uint64_t)offset, &patch_bytes);
        if (patch_size <= 0) continue;

        long target = targets[i].base + offset;
        if (memoryBackup(mem_handle, target, patch_size) &&
            WriteBaseHex(target, patch_bytes, patch_size) == 0) {
            result = 0;
        }
        free(patch_bytes);
    }
    kill(pid, SIGCONT);

    close(mem_handle);
    mem_handle = -1;
    return result;
}

int resPatchByName(PACKAGENAME4patch packageName, const char *funcName, const char *offsetModifierStr, const char *moduleName) {
    int pid = getPID(packageName);
    if (pid == 0) return -1;

    long modifier = 0;
    if (!parseModifier(offsetModifierStr, &modifier)) return -1;

    SymbolTarget targets[MAX_FOUND_MODULES];
    int count = findSymbolTargets(pid, funcName, moduleName, targets);
    if (count == 0) return -1;

    mem_handle = openMem(pid, O_RDWR);
    if (mem_handle == -1) return -1;

    int result = -1;
    kill(pid, SIGSTOP);
    for (int i = 0; i < count; i++) {
        long target = targets[i].base + targets[i].rva + modifier;
        if (restoreAt(target)) result = 0;
    }
    kill(pid, SIGCONT);

    close(mem_handle);
    mem_handle = -1;
    return result;
}

int hookMethodByName(PACKAGENAME4patch packageName, const char *func1Name, const char *func2Name, const char *moduleName) {
    int pid = getPID(packageName);
    if (pid == 0) return -1;

    SymbolTarget from[MAX_FOUND_MODULES], to[MAX_FOUND_MODULES];
    int count = findSymbolTargets(pid, func1Name, moduleName, from);
    int to_count = findSymbolTargets(pid, func2Name, moduleName, to);
    if (count == 0 || to_count == 0) return -1;

    mem_handle = openMem(pid, O_RDWR);
    if (mem_handle == -1) return -1;

    int result = -1;
    kill(pid, SIGSTOP);
    for (int i = 0; i < count; i++) {
        for (int k = 0; k < to_count; k++) {
            if (from[i].base != to[k].base) continue;

            unsigned char patch_bytes[4];
            if (!encodeBranch(to[k].rva - from[i].rva, patch_bytes)) break;

            long target = from[i].base + from[i].rva;
            if (memoryBackup(mem_handle, target, 4) &&
                WriteBaseHex(target, patch_bytes, 4) == 0) {
                result = 0;
            }
            break;
        }
    }
    kill(pid, SIGCONT);

    close(mem_handle);
    mem_handle = -1;
    return result;
}

#include "ChamsExt.h"

