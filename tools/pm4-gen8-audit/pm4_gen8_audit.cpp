// SPDX-License-Identifier: BSD-2-Clause-Patent
// Emits serialized CommandBatch files through the PM4 emitter for a chosen
// chip (default: Adreno 810) and reports every Mesa register builder that was
// asked for a register variant the chip does not have. Mesa's generated pack
// builders hit `assert(!"invalid variant")` and return register 0 in that case,
// so this links with -Wl,--wrap=__assert_fail and records each failure.
//
// usage: pm4_gen8_audit [--chip 0x44010000] [--rd-dir DIR] [--words-dir DIR] [--gmem-ib2] batch.bin...

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

#include "pm4_a740/pm4_a740_cabi.h"

extern "C" const char *nm_pm4_a740_last_error_detail(void);

static std::map<std::string, unsigned> g_failures;
static const char *g_current = "";

extern "C" void __real___assert_fail(const char *, const char *, unsigned, const char *);
extern "C" void __wrap___assert_fail(const char *expr, const char *file, unsigned line, const char *func) {
    if (std::strstr(expr, "invalid variant") == nullptr) {
        __real___assert_fail(expr, file, line, func);
        return;
    }
    static unsigned long calls = 0;
    if (++calls > 2000000ul) {
        std::fprintf(stderr, "too many invalid-variant hits (emitter looping?); last: %s\n", func);
        std::exit(3);
    }
    std::string key = std::string(func);
    g_failures[key]++;
    (void)g_current;
}

int main(int argc, char **argv) {
    uint32_t chip = NM_ADRENO810_CHIP_ID;
    const char *rd_dir = nullptr;
    const char *words_dir = nullptr;
    std::vector<const char *> files;
    bool gmem_ib2 = false;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--chip") && i + 1 < argc) chip = (uint32_t)std::strtoul(argv[++i], nullptr, 0);
        else if (!std::strcmp(argv[i], "--rd-dir") && i + 1 < argc) rd_dir = argv[++i];
        else if (!std::strcmp(argv[i], "--words-dir") && i + 1 < argc) words_dir = argv[++i];
        else if (!std::strcmp(argv[i], "--gmem-ib2")) gmem_ib2 = true; // the driver's IB size and tile bodies in IB2
        else files.push_back(argv[i]);
    }
    if (nm_pm4_select_chip(chip) != 0) {
        std::fprintf(stderr, "unsupported chip 0x%08x\n", chip);
        return 2;
    }
    int bad = 0;
    for (const char *path : files) {
        g_current = path;
        std::ifstream ifs(path, std::ios::binary);
        std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        NmPm4SegmentedResult res{};
        NmPm4EmitConfig cfg{};
        cfg.max_dwords_per_ib = gmem_ib2 ? 65536 : 4096;
        if (gmem_ib2) cfg.flags |= NM_PM4_EMIT_FLAG_GMEM_IB2;
        cfg.max_bo_refs_per_ib = 256;
        cfg.max_relocs_per_ib = 1024;
        cfg.max_segments = 128;
        cfg.chip_id = chip;
        NmEmitStatus st = nm_pm4_a740_emit_batch(bytes.data(), bytes.size(), 7, &cfg, &res);
        if (st != NM_EMIT_OK) {
            std::printf("FAIL %s: emit status %d (%s)\n", path, (int)st, nm_pm4_a740_last_error_detail());
            bad++;
            continue;
        }
        std::printf("ok   %s: %u words, %u segments\n", path, res.word_count, res.segment_count);
        std::string base = path;
        size_t slash = base.find_last_of('/');
        if (slash != std::string::npos) base = base.substr(slash + 1);
        if (words_dir) {
            std::string out = std::string(words_dir) + "/" + base + ".words";
            if (FILE *f = std::fopen(out.c_str(), "wb")) {
                std::fwrite(res.words, 4, res.word_count, f);
                if (res.ib2_word_count) std::fwrite(res.ib2_words, 4, res.ib2_word_count, f);
                std::fclose(f);
            }
        }
        if (rd_dir) {
            std::string out = std::string(rd_dir) + "/" + base + ".rd";
            nm_pm4_a740_write_rd(&res, 0x0000000105000000ULL, out.c_str());
        }
        nm_pm4_a740_result_free(&res);
    }
    std::printf("\n%zu register builder(s) asked for a variant this chip lacks:\n", g_failures.size());
    for (auto &kv : g_failures) std::printf("  %5u x %s\n", kv.second, kv.first.c_str());
    return (bad || !g_failures.empty()) ? 1 : 0;
}
