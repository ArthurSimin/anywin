/* rebase fixture, built twice (RBX = rb_a, rb_b) at the same --image-base: one of the two must be
 * moved by the relinker. Function pointers, pointers to strings and a pointer to a global are
 * data relocations inside the DLL. */
#include <windows.h>

static int RBX_value = 1000;
static int RBX_add(int x) { return x + RBX_value; }
static int RBX_mul(int x) { return x * 3; }
static int (*RBX_table[])(int) = {RBX_add, RBX_mul};
static const char *RBX_names[] = {"RBX-alpha", "RBX-beta"};
static int *RBX_ptr = &RBX_value;

__declspec(dllexport) int RBX_call(int i, int x) { return RBX_table[i](x); }
__declspec(dllexport) const char *RBX_name(int i) { return RBX_names[i]; }
__declspec(dllexport) int RBX_read(void) { return *RBX_ptr; }
