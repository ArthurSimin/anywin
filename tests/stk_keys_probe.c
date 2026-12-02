#include <stdio.h>
#include <stdint.h>
#include <string.h>
#define SDLCALL __cdecl
typedef struct SDL_Window SDL_Window;
typedef struct { uint32_t type; uint8_t pad[52]; } SDL_Event;
int SDLCALL SDL_Init(uint32_t);
SDL_Window *SDLCALL SDL_CreateWindow(const char *, int, int, int, int, uint32_t);
int SDLCALL SDL_PollEvent(SDL_Event *);
void SDLCALL SDL_Delay(uint32_t);
uint32_t SDLCALL SDL_GetTicks(void);
const char *SDLCALL SDL_GetKeyName(int32_t);
const char *SDLCALL SDL_GetScancodeName(int);
int main(int argc, char **argv) {
    SDL_Init(0x20);
    SDL_Window *w = SDL_CreateWindow("keyprobe", 0, 0, 320, 240, 4);
    printf("win %p\n", (void*)w); fflush(stdout);
    uint32_t t0 = SDL_GetTicks();
    while (SDL_GetTicks() - t0 < 8000) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            uint8_t *p = (uint8_t*)&e;
            if (e.type == 0x300 || e.type == 0x301) {
                int32_t sc, sym; memcpy(&sc, p + 16, 4); memcpy(&sym, p + 20, 4);
                printf("%s rep=%d sc=%d(%s) sym=0x%x(%s)\n", e.type == 0x300 ? "DOWN" : "UP  ", p[13], sc,
                       SDL_GetScancodeName(sc), sym, SDL_GetKeyName(sym));
                fflush(stdout);
            }
        }
        SDL_Delay(5);
    }
    return 0;
}
