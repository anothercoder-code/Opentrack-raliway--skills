#ifndef RB_OT_EXCEPTION_H
#define RB_OT_EXCEPTION_H

typedef void (*RbExceptionAction)(void *context);

typedef struct {
    unsigned code;
    void *exception; /* Borrowed NSException* when code == 100000. */
    void *data1;
    void *data2;
} RbException;

int rb_exception_init(void);
/* Returns: 1 = normal return, 0 = caught OpenStep exception, -1 = unavailable/invalid. */
int rb_exception_invoke(RbExceptionAction action, void *context, RbException *error);

#ifdef RB_TEST_HARNESS
typedef int (*RbExceptionMockInvoke)(RbExceptionAction action, void *context, RbException *error);
void rb_exception_set_mock(RbExceptionMockInvoke mock_fn);
#endif

#endif
