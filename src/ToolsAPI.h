#ifndef OE_TOOLS_API_H
#define OE_TOOLS_API_H

#define OE_TOOLS_API_VERSION 6
#define OE_TOOLS_DLL L"Toolsx86_64.dll"
#define OE_TOOLS_NATIVE_BSP_MAX 32768

typedef struct {
    unsigned version;
    void *owner;
    char **(*listFiles)(const char *directory, const char *extension, int *count);
    void (*freeFileList)(char **files);
    int (*readFile)(const char *name, void **data);
    void (*freeFile)(void *data);
    const char *game;
    int (*readResource)(int id, void *buffer, int capacity);
    int (*readCartridge)(const char *name, void *buffer, int capacity);
    int (*readDsImage)(int tile, int frame, unsigned char *rgba, int capacity,
                       int *width, int *height, float *worldWidth, float *worldHeight);
    const char *(*spriteModel)(unsigned texel);
    int (*buildNativeBsp)(const char *proc, const char *source, void *buffer, int capacity);
    const char *(*levelStem)(int slot);
} oeToolsHost_t;

typedef int (*oeToolsEditor_t)(const oeToolsHost_t *host);

#endif
