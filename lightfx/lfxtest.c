// Loads LightFX.dll from its own folder the way a game does, and exercises it.
#include <windows.h>
#include <stdio.h>

typedef unsigned int (*FN0)(void);
typedef unsigned int (*FN_LIGHT)(unsigned int, unsigned int);
typedef unsigned int (*FN_ACTEX)(unsigned int, unsigned int, unsigned int, unsigned int);
typedef unsigned int (*FN_NUM)(unsigned int*);
typedef unsigned int (*FN_NUML)(unsigned int, unsigned int*);
typedef unsigned int (*FN_DESC)(unsigned int, char*, unsigned int, unsigned char*);
typedef unsigned int (*FN_LDESC)(unsigned int, unsigned int, char*, unsigned int);

#define GET(type, name) type name = (type)GetProcAddress(dll, #name); if (!name) { printf("missing export %s\n", #name); return 1; }

int main(void)
{
    HMODULE dll = LoadLibraryA("LightFX.dll");
    char path[MAX_PATH], text[256];
    unsigned int n = 0, lights = 0, i, r;
    unsigned char type = 0;
    if (!dll) { printf("LoadLibrary failed %lu\n", GetLastError()); return 1; }
    GetModuleFileNameA(dll, path, MAX_PATH);
    printf("loaded %s (%d-bit)\n", path, (int)sizeof(void*) * 8);
    {
        GET(FN0, LFX_Initialize) GET(FN0, LFX_Release) GET(FN0, LFX_Reset) GET(FN0, LFX_Update)
        GET(FN_LIGHT, LFX_Light) GET(FN_ACTEX, LFX_ActionColorEx) GET(FN_NUM, LFX_GetNumDevices)
        GET(FN_NUML, LFX_GetNumLights) GET(FN_DESC, LFX_GetDeviceDescription) GET(FN_LDESC, LFX_GetLightDescription)

        r = LFX_Initialize();
        printf("LFX_Initialize = %u\n", r);
        if (r != 0) return 2;
        LFX_GetNumDevices(&n);
        LFX_GetDeviceDescription(0, text, sizeof text, &type);
        LFX_GetNumLights(0, &lights);
        printf("devices=%u '%s' type=%u lights=%u\n", n, text, type, lights);
        for (i = 0; i < lights; i++) { LFX_GetLightDescription(0, i, text, sizeof text); printf("  light %u: %s\n", i, text); }

        // 200 updates in a tight loop, as a game would: must not stall and must end on green.
        for (i = 0; i < 200; i++) { LFX_Reset(); LFX_Light(0x07FFFFFF, i == 199 ? 0xFF00FF00 : 0xFF000000 | (i * 77777)); LFX_Update(); }
        printf("green on all lights\n");
        Sleep(2500);
        LFX_Reset(); LFX_ActionColorEx(0x07FFFFFF, 1, 0xFFFF0000, 0xFF0000FF); printf("update = %u (morph red/blue)\n", LFX_Update());
        Sleep(4000);
        LFX_Reset(); LFX_Light(0x07FFFFFF, 0xFFFF0000); LFX_Update();
        printf("steady red\n");
        Sleep(500);
        printf("LFX_Release = %u\n", LFX_Release());
    }
    return 0;
}
