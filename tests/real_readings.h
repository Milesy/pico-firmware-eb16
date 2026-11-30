/*
 * Raw readings taken from the sampler during a boot, round pulses where a first
 * version of the decoder lost data writes. Each line of readings is one pulse,
 * in the layout of pulse.h.
 */
/* glitch before a data write (pulses 208 and 209) */
static const uint32_t real_glitch_208[] = {0x00000005};
static const uint32_t real_after_208[] = {0x00000004, 0x00000004, 0x00000004, 0x00000004, 0x00000004, 0x00000006, 0x00000006, 0x00000006, 0x00000006, 0x0000000f};
/* glitch before a data write of 0x00FF (pulses 230 and 231) */
static const uint32_t real_glitch_230[] = {0x00000ffd};
static const uint32_t real_after_230[] = {0x00000004, 0x00000004, 0x00000004, 0x00000004, 0x00000004, 0x00000006, 0x00000006, 0x00000006, 0x00000006, 0x0000000f};
/* glitch before a write then read (pulses 2216 and 2217) */
static const uint32_t real_glitch_2216[] = {0x000000c5};
static const uint32_t real_after_2216[] = {0x00000004, 0x00000004, 0x00000004, 0x00000004, 0x00000004, 0x00000006, 0x00000006, 0x00000006, 0x00000006, 0x0000000e, 0x0000000a, 0x0000000a, 0x0000000a, 0x0000000a, 0x0000000a, 0x0000000a, 0x0000000a, 0x0000000e, 0x0000000e, 0x0000000e, 0x0000000f};
/* The next write's strobe already low as the address pulse closed (pulse 325).
 * The three earlier readings and the closing one of pulse 324, then 325. */
static const uint32_t real_before_325[] = {0x000007de, 0x000007de, 0x000007de, 0x000ff005};
static const uint32_t real_pulse_325[] = {0x00000004, 0x00000004, 0x00000004, 0x00000004, 0x00000004, 0x00000006, 0x00000006, 0x00000006, 0x00000006, 0x00000007};
