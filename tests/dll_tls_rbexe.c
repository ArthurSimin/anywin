/* exe for the rebase fixture: imports both DLLs statically */
#include <windows.h>
#include <stdio.h>

__declspec(dllimport) int rb_a_call(int, int);
__declspec(dllimport) const char *rb_a_name(int);
__declspec(dllimport) int rb_a_read(void);
__declspec(dllimport) int rb_b_call(int, int);
__declspec(dllimport) const char *rb_b_name(int);
__declspec(dllimport) int rb_b_read(void);

int main(void)
{
    printf("a: call0=%d call1=%d name=%s read=%d\n", rb_a_call(0, 5), rb_a_call(1, 5), rb_a_name(1), rb_a_read());
    printf("b: call0=%d call1=%d name=%s read=%d\n", rb_b_call(0, 5), rb_b_call(1, 5), rb_b_name(0), rb_b_read());
    return 0;
}
