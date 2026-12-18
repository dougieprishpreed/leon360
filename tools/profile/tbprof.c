// leon360: a qemu TCG plugin that counts the guest instructions each translation block executes, per guest thread
// (vcpu), with the loads/stores and floating-point instructions among them. The big-endian test host (host/main.cpp)
// runs the same PowerPC code as the console's game thread, so these counts rank the game's functions by work the way
// an in-order core like the Xenon pays for them (cache misses and load-hit-stores aside).
//
//   qemu-ppc -plugin tools/profile/libtbprof.so,out=PREFIX,mark=0xADDR build-host/leon360_host ...
//
// mark: the address of a function (nm: l360_profile_mark) whose every call writes a snapshot PREFIX.N (N = 0, 1, ...):
// "pc insns mem fp count[vcpu0] count[vcpu1] ... ; lhs[vcpu0] lhs[vcpu1] ..." for every block executed so far; the
// difference of two snapshots is the work between the two calls (tools/profile/tbprof_report.py). A last snapshot
// PREFIX.end at exit.
//
// lhs=1 also models the Xenon's load-hit-stores: a load that reads a byte its thread stored fewer than lhswin
// (default 32) instructions before counts as one, against the load's block. That is how the Xenon stalls on a value
// still in its store queue: a float converted through the stack, a field read back right after it was written. Each
// thread keeps its last 16 stores. It costs memory callbacks on every load and store (several times slower).
//
// Built against qemu's include/qemu/qemu-plugin.h (tools/profile/build_qemu.sh).
#include <glib.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <qemu-plugin.h>

QEMU_PLUGIN_EXPORT int qemu_plugin_version = QEMU_PLUGIN_VERSION;

#define MAX_VCPUS 32

typedef struct Block {
    uint64_t pc;
    uint32_t insns, mem, fp;
    uint64_t count[MAX_VCPUS];
    uint64_t lhs[MAX_VCPUS];
    struct Block* next;  // all blocks, newest first
} Block;

// an instruction's place, for its memory callback
typedef struct Insn {
    Block* block;
    uint32_t index;
} Insn;

// per thread: instructions executed (at the start of the block running) and the last stores
#define STORES 16
typedef struct Store {
    uint64_t at, time;
    uint32_t size;
} Store;
typedef struct Thread {
    uint64_t time, blockStart;
    Store stores[STORES];
    uint32_t next;
} Thread;
static Thread gThreads[MAX_VCPUS];
static int gLhs;
static uint64_t gLhsWindow = 32;

static Block* gBlocks;
static GMutex gLock;
static uint64_t gMark;
static char gOut[512] = "tbprof";
static int gSnapshot;
static int gMaxVcpu;

// A PowerPC instruction word: a load or store (memory access), a floating-point operation.
static void classify(uint32_t w, uint32_t* mem, uint32_t* fp)
{
    const uint32_t op = w >> 26;
    if (op >= 32 && op <= 55) {  // lwz .. stfdu (integer and FP loads/stores)
        (*mem)++;
        if (op >= 48) {
            (*fp)++;
        }
        return;
    }
    if (op == 58 || op == 62) {  // ld/lwa, std
        (*mem)++;
        return;
    }
    if (op == 56 || op == 60 || op == 4) {  // psq_l/psq_st on Gekko, VMX: counted as FP work
        (*fp)++;
        return;
    }
    if (op == 59 || op == 63) {
        (*fp)++;
        return;
    }
    if (op == 31) {
        const uint32_t xo = (w >> 1) & 0x3FF;
        // the X-form loads and stores (lwzx, stwx, lbzx, lhzx, sthx, stbx, lfsx, stfsx, ..., lwbrx, stwbrx, ...)
        switch (xo) {
        case 23: case 55: case 87: case 119: case 151: case 183: case 215: case 247: case 279: case 311: case 343:
        case 375: case 407: case 439: case 534: case 662: case 790: case 918: case 20: case 150: case 21: case 149:
        case 53: case 181: case 341: case 373:
            (*mem)++;
            return;
        case 535: case 567: case 599: case 631: case 663: case 695: case 727: case 759: case 983:
            (*mem)++;
            (*fp)++;
            return;
        default:
            return;
        }
    }
}

static void dump(const char* suffix)
{
    char path[600];
    snprintf(path, sizeof path, "%s.%s", gOut, suffix);
    FILE* f = fopen(path, "w");
    if (!f) {
        return;
    }
    g_mutex_lock(&gLock);
    const int vcpus = gMaxVcpu + 1;
    for (Block* b = gBlocks; b; b = b->next) {
        uint64_t total = 0;
        for (int v = 0; v < vcpus; v++) {
            total += b->count[v];
        }
        if (!total) {
            continue;
        }
        fprintf(f, "%" PRIx64 " %u %u %u", b->pc, b->insns, b->mem, b->fp);
        for (int v = 0; v < vcpus; v++) {
            fprintf(f, " %" PRIu64, b->count[v]);
        }
        if (gLhs) {
            fputs(" ;", f);
            for (int v = 0; v < vcpus; v++) {
                fprintf(f, " %" PRIu64, b->lhs[v]);
            }
        }
        fputc('\n', f);
    }
    g_mutex_unlock(&gLock);
    fclose(f);
}

static void onExec(unsigned int vcpu, void* udata)
{
    Block* b = (Block*) udata;
    if (vcpu < MAX_VCPUS) {
        b->count[vcpu]++;
        if ((int) vcpu > gMaxVcpu) {
            gMaxVcpu = (int) vcpu;
        }
        Thread* t = &gThreads[vcpu];
        t->blockStart = t->time;
        t->time += b->insns;
    }
}

static void onMem(unsigned int vcpu, qemu_plugin_meminfo_t info, uint64_t vaddr, void* udata)
{
    if (vcpu >= MAX_VCPUS) {
        return;
    }
    const Insn* in = (const Insn*) udata;
    Thread* t = &gThreads[vcpu];
    const uint64_t now = t->blockStart + in->index;
    const uint32_t size = 1u << qemu_plugin_mem_size_shift(info);
    if (qemu_plugin_mem_is_store(info)) {
        Store* s = &t->stores[t->next++ % STORES];
        s->at = vaddr;
        s->size = size;
        s->time = now;
        return;
    }
    for (int i = 0; i < STORES; i++) {
        const Store* s = &t->stores[i];
        if (now - s->time < gLhsWindow && vaddr < s->at + s->size && s->at < vaddr + size) {
            in->block->lhs[vcpu]++;
            return;
        }
    }
}

static void onMark(unsigned int vcpu, void* udata)
{
    char name[32];
    snprintf(name, sizeof name, "%d", gSnapshot++);
    dump(name);
}

static void onTranslate(qemu_plugin_id_t id, struct qemu_plugin_tb* tb)
{
    Block* b = (Block*) calloc(1, sizeof(Block));
    b->pc = qemu_plugin_tb_vaddr(tb);
    const size_t n = qemu_plugin_tb_n_insns(tb);
    b->insns = (uint32_t) n;
    for (size_t i = 0; i < n; i++) {
        struct qemu_plugin_insn* insn = qemu_plugin_tb_get_insn(tb, i);
        uint8_t bytes[4] = {0};
        if (qemu_plugin_insn_data(insn, bytes, sizeof bytes) == 4) {
            const uint32_t w = (uint32_t) bytes[0] << 24 | (uint32_t) bytes[1] << 16 | (uint32_t) bytes[2] << 8 | bytes[3];
            classify(w, &b->mem, &b->fp);
        }
        if (gMark && qemu_plugin_insn_vaddr(insn) == gMark) {
            qemu_plugin_register_vcpu_insn_exec_cb(insn, onMark, QEMU_PLUGIN_CB_NO_REGS, 0);
        }
        if (gLhs) {
            Insn* in = (Insn*) malloc(sizeof(Insn));
            in->block = b;
            in->index = (uint32_t) i;
            qemu_plugin_register_vcpu_mem_cb(insn, onMem, QEMU_PLUGIN_CB_NO_REGS, QEMU_PLUGIN_MEM_RW, in);
        }
    }
    g_mutex_lock(&gLock);
    b->next = gBlocks;
    gBlocks = b;
    g_mutex_unlock(&gLock);
    qemu_plugin_register_vcpu_tb_exec_cb(tb, onExec, QEMU_PLUGIN_CB_NO_REGS, b);
}

static void onExit(qemu_plugin_id_t id, void* p)
{
    dump("end");
}

QEMU_PLUGIN_EXPORT int qemu_plugin_install(qemu_plugin_id_t id, const qemu_info_t* info, int argc, char** argv)
{
    for (int i = 0; i < argc; i++) {
        if (!strncmp(argv[i], "out=", 4)) {
            snprintf(gOut, sizeof gOut, "%s", argv[i] + 4);
        } else if (!strncmp(argv[i], "mark=", 5)) {
            gMark = strtoull(argv[i] + 5, 0, 0);
        } else if (!strncmp(argv[i], "lhs=", 4)) {
            gLhs = atoi(argv[i] + 4);
        } else if (!strncmp(argv[i], "lhswin=", 7)) {
            gLhsWindow = strtoull(argv[i] + 7, 0, 0);
        }
    }
    g_mutex_init(&gLock);
    qemu_plugin_register_vcpu_tb_trans_cb(id, onTranslate);
    qemu_plugin_register_atexit_cb(id, onExit, 0);
    return 0;
}
