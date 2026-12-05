// nrfx settings. We use only the MDK and the register helpers (hal/) that
// TinyUSB's nRF driver includes, no nrfx drivers, so nothing is enabled.
#ifndef NRFX_CONFIG_H__
#define NRFX_CONFIG_H__

#if defined(NRF52840_XXAA)
#include <templates/nrfx_config_nrf52840.h>
#else
#error "This firmware is for the nRF52840 only."
#endif

#endif
