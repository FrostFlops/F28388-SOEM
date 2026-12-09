/* pre-include for TI armcl: CherryECAT ec_util.h only knows __CC_ARM/__GNUC__/IAR */
#define __USED __attribute__((used))
#define __WEAK __attribute__((weak))
#define __PACKED __attribute__((packed))
#define __PACKED_STRUCT struct __attribute__((packed))
#define __PACKED_UNION union __attribute__((packed))
#define __ALIGNED(x) __attribute__((aligned(x)))
#define CONFIG_EC_TIMESTAMP_CUSTOM 1
