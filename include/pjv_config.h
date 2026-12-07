#ifndef PJV_CONFIG_H
#define PJV_CONFIG_H

/* Set to 1 to include JSON/BIN snapshot conversion in the device library. */
#ifndef PJV_HOST_CONVERTER
#if defined(PJV_CONFIGURED_HOST_CONVERTER)
#define PJV_HOST_CONVERTER PJV_CONFIGURED_HOST_CONVERTER
#else
#define PJV_HOST_CONVERTER 0
#endif
#endif

#if PJV_HOST_CONVERTER != 0 && PJV_HOST_CONVERTER != 1
#error "PJV_HOST_CONVERTER must be 0 or 1"
#endif
#if defined(PJV_CONFIGURED_HOST_CONVERTER) && PJV_HOST_CONVERTER != PJV_CONFIGURED_HOST_CONVERTER
#error "Set PJV_HOST_CONVERTER consistently in pjv_config.h or in global C compiler flags"
#endif

#define PJV_SNAPSHOT_EXTENSION "bin"

#endif
