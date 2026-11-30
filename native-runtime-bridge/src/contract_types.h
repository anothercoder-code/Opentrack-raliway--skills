#ifndef RB_CONTRACT_TYPES_H
#define RB_CONTRACT_TYPES_H

typedef struct {
    const char *cls;
    const char *selector;
    const char *types;
    unsigned rva;
    int is_class;
    unsigned char prefix[16];
} RbMethodContract;

typedef struct {
    const char *name;
    unsigned rva;
    unsigned size;
} RbClassContract;

typedef struct {
    const char *cls;
    const char *name;
    const char *types;
    int offset;
} RbIvarContract;

#endif
