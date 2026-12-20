/* kmod_info for a plain IOKit kext. IOKit loads the class from the personality. */
#include <mach/mach_types.h>
#include <mach/kmod.h>

#define MT_STR_(x) #x
#define MT_STR(x)  MT_STR_(x)

extern kern_return_t _start(kmod_info_t *ki, void *data);
extern kern_return_t _stop(kmod_info_t *ki, void *data);

__attribute__((visibility("default")))
KMOD_EXPLICIT_DECL(MODULE_NAME, MT_STR(MODULE_VERSION), _start, _stop)

__private_extern__ kmod_start_func_t *_realmain = 0;
__private_extern__ kmod_stop_func_t *_antimain = 0;
__private_extern__ int _kext_apple_cc = __APPLE_CC__;
