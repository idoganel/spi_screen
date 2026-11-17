#ifndef ENCODER_H
#define ENCODER_H

#include <stdint.h>

/* EC11 rotary encoder on GPT1 in hardware quadrature-decoder mode:
 * PHA = GPIO10/BP.5 (gpt1_0), PHB = GPIO11/BP.6 (gpt1_1). Needs the
 * LaunchPad I2C1 sensor shunts J15/J18 removed (docs/hardware.md). */
void encoder_init(void);
uint32_t encoder_raw(void);
unsigned encoder_width(void);
/* Nonzero once the decoder has seen both phases change in one sample,
 * i.e. the knob moved faster than the filter/sample rate can follow. */
int encoder_double_transition(void);

#endif
