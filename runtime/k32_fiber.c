/* kernel32: fibers.
 *
 * A fiber is a record (first field: the user data, so GetFiberData() = *(void **)GetCurrentFiber())
 * plus, for created fibers, an mmap'd stack with a guard page. gs:[0x20] (NT_TIB.FiberData) holds
 * the current fiber, and SwitchToFiber keeps the TEB's StackBase, StackLimit and
 * DeallocationStack in step with the fiber that runs, so SEH and stack checks see the right stack.
 * The register switch saves every Windows non-volatile register (rbx, rbp, rdi, rsi, r12-r15,
 * xmm6-xmm15) plus MXCSR and the x87 control word. Fiber local storage stays per thread. */
#include "aw.h"
#include "k32.h"
#include <errno.h>
#include <sys/mman.h>
#include <unistd.h>

#define ERR_INVALID_PARAMETER 87
#define ERR_NOT_ENOUGH_MEMORY 8
#define ERR_ALREADY_FIBER 1280
#define ERR_ALREADY_THREAD 1281

#define TEB_STACKBASE 0x08
#define TEB_STACKLIMIT 0x10
#define TEB_FIBERDATA 0x20
#define TEB_DEALLOC 0x1478

struct fiber {
    void *data;  /* must stay first */
    void *rsp;   /* saved stack pointer while switched out */
    void *stack_base, *stack_limit, *dealloc;
    void *mem;   /* mmap'd stack (created fibers) */
    size_t mem_size;
    void *start;
    int is_thread; /* the converted thread itself */
};

void aw_fiber_swap(void **save_rsp, void *new_rsp) __attribute__((ms_abi));
void aw_fiber_entry(void);
void WINAPI __aw_kernel32_ExitThread(DWORD code);

__asm__(".text\n"
        ".globl aw_fiber_swap\n"
        "aw_fiber_swap:\n"
        "\tpush %rbp\n\tpush %rbx\n\tpush %rdi\n\tpush %rsi\n\tpush %r12\n\tpush %r13\n\tpush %r14\n\tpush %r15\n"
        "\tsub $168, %rsp\n"
        "\tmovups %xmm6, 0(%rsp)\n\tmovups %xmm7, 16(%rsp)\n\tmovups %xmm8, 32(%rsp)\n\tmovups %xmm9, 48(%rsp)\n"
        "\tmovups %xmm10, 64(%rsp)\n\tmovups %xmm11, 80(%rsp)\n\tmovups %xmm12, 96(%rsp)\n\tmovups %xmm13, 112(%rsp)\n"
        "\tmovups %xmm14, 128(%rsp)\n\tmovups %xmm15, 144(%rsp)\n"
        "\tstmxcsr 160(%rsp)\n\tfnstcw 164(%rsp)\n"
        "\tmov %rsp, (%rcx)\n"
        "\tmov %rdx, %rsp\n"
        "\tldmxcsr 160(%rsp)\n\tfldcw 164(%rsp)\n"
        "\tmovups 0(%rsp), %xmm6\n\tmovups 16(%rsp), %xmm7\n\tmovups 32(%rsp), %xmm8\n\tmovups 48(%rsp), %xmm9\n"
        "\tmovups 64(%rsp), %xmm10\n\tmovups 80(%rsp), %xmm11\n\tmovups 96(%rsp), %xmm12\n\tmovups 112(%rsp), %xmm13\n"
        "\tmovups 128(%rsp), %xmm14\n\tmovups 144(%rsp), %xmm15\n"
        "\tadd $168, %rsp\n"
        "\tpop %r15\n\tpop %r14\n\tpop %r13\n\tpop %r12\n\tpop %rsi\n\tpop %rdi\n\tpop %rbx\n\tpop %rbp\n"
        "\tret\n"
        ".globl aw_fiber_entry\n"
        "aw_fiber_entry:\n"
        "\t.cfi_startproc\n\t.cfi_undefined rip\n"
        "\tmov %r12, %rcx\n"
        "\tsub $32, %rsp\n"
        "\tcall aw_fiber_main\n"
        "\tint3\n"
        "\t.cfi_endproc\n");

static inline uint8_t *teb(void) { return (uint8_t *)aw_teb_current(); }
static inline struct fiber *cur_fiber(void) { return *(struct fiber **)(teb() + TEB_FIBERDATA); }

/* first code run on a new fiber: the fiber procedure; returning from it ends the thread */
void AWCALL aw_fiber_main(struct fiber *f)
{
    ((void(AWCALL *)(void *))f->start)(f->data);
    __aw_kernel32_ExitThread(0);
}

static void *failp(DWORD e)
{
    aw_set_last_error(e);
    return NULL;
}

static void save_teb(struct fiber *f)
{
    uint8_t *t = teb();
    f->stack_base = *(void **)(t + TEB_STACKBASE);
    f->stack_limit = *(void **)(t + TEB_STACKLIMIT);
    f->dealloc = *(void **)(t + TEB_DEALLOC);
}

static void load_teb(struct fiber *f)
{
    uint8_t *t = teb();
    *(void **)(t + TEB_STACKBASE) = f->stack_base;
    *(void **)(t + TEB_STACKLIMIT) = f->stack_limit;
    *(void **)(t + TEB_DEALLOC) = f->dealloc;
    *(struct fiber **)(t + TEB_FIBERDATA) = f;
}

API(kernel32, void *, ConvertThreadToFiberEx, (void *param, DWORD flags))
{
    (void)flags;
    if (cur_fiber())
        return failp(ERR_ALREADY_FIBER);
    struct fiber *f = calloc(1, sizeof *f);
    if (!f)
        return failp(ERR_NOT_ENOUGH_MEMORY);
    f->data = param;
    f->is_thread = 1;
    save_teb(f);
    *(struct fiber **)(teb() + TEB_FIBERDATA) = f;
    return f;
}

API(kernel32, void *, ConvertThreadToFiber, (void *param)) { return __aw_kernel32_ConvertThreadToFiberEx(param, 0); }

API(kernel32, BOOL, ConvertFiberToThread, (void))
{
    struct fiber *f = cur_fiber();
    if (!f || !f->is_thread) {
        aw_set_last_error(ERR_ALREADY_THREAD);
        return FALSE;
    }
    *(struct fiber **)(teb() + TEB_FIBERDATA) = NULL;
    free(f);
    return TRUE;
}

API(kernel32, BOOL, IsThreadAFiber, (void)) { return cur_fiber() != NULL; }

API(kernel32, void *, CreateFiberEx, (SIZE_T commit, SIZE_T reserve, DWORD flags, void *start, void *param))
{
    (void)commit;
    (void)flags;
    if (!start)
        return failp(ERR_INVALID_PARAMETER);
    size_t pg = 4096;
    size_t size = reserve ? reserve : (1u << 20);
    if (size < (128u << 10))
        size = 128u << 10;
    size = (size + pg - 1) & ~(pg - 1);
    struct fiber *f = calloc(1, sizeof *f);
    if (!f)
        return failp(ERR_NOT_ENOUGH_MEMORY);
    void *mem = mmap(NULL, size + pg, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (mem == MAP_FAILED) {
        free(f);
        return failp(ERR_NOT_ENOUGH_MEMORY);
    }
    mprotect(mem, pg, PROT_NONE); /* guard page */
    f->data = param;
    f->start = start;
    f->mem = mem;
    f->mem_size = size + pg;
    f->dealloc = mem;
    f->stack_limit = (uint8_t *)mem + pg;
    f->stack_base = (uint8_t *)mem + size + pg;
    /* initial frame as aw_fiber_swap leaves it: 168 bytes of xmm/control state, eight GPR slots,
     * and the return address; r12 carries the fiber for aw_fiber_entry */
    uint64_t *top = (uint64_t *)((uintptr_t)f->stack_base & ~(uintptr_t)15);
    uint8_t *frame = (uint8_t *)top - 256;
    memset(frame, 0, 256);
    *(uint32_t *)(frame + 160) = 0x1f80; /* MXCSR */
    *(uint16_t *)(frame + 164) = 0x37f;  /* x87 control word */
    uint64_t *gpr = (uint64_t *)(frame + 168); /* r15 r14 r13 r12 rsi rdi rbx rbp */
    gpr[3] = (uint64_t)(uintptr_t)f;
    gpr[8] = (uint64_t)(uintptr_t)aw_fiber_entry;
    f->rsp = frame;
    return f;
}

API(kernel32, void *, CreateFiber, (SIZE_T stack, void *start, void *param))
{
    return __aw_kernel32_CreateFiberEx(stack, stack, 0, start, param);
}

API(kernel32, void, SwitchToFiber, (void *to))
{
    struct fiber *cur = cur_fiber(), *t = to;
    if (!t || !cur || t == cur)
        return;
    save_teb(cur);
    load_teb(t);
    aw_fiber_swap(&cur->rsp, t->rsp);
}

API(kernel32, void, DeleteFiber, (void *fiber))
{
    struct fiber *f = fiber;
    if (!f)
        return;
    if (f == cur_fiber()) /* deleting the running fiber ends the thread */
        __aw_kernel32_ExitThread(0);
    if (f->mem)
        munmap(f->mem, f->mem_size);
    free(f);
}
