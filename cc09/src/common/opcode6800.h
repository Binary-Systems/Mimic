/* opcode6800.h — Motorola 6800 encoder.
 * A bare address that is not known yet needs '<' or '>'.
 * A known value of 0..255 with no prefix is direct. Indexed is unsigned ,X.
 */
#ifndef OPCODE6800_H
#define OPCODE6800_H

#include <stdint.h>

/* eval returns 0 and a value, 1 when the value is not known yet, or -1. */
typedef int (*op6800_eval_fn)(const char *expr, int *value, void *ctx);

/* Bytes written to out, or -1. out holds at least 4 bytes. */
int op6800_encode(const char *mnem, const char *operand, int pc,
                  op6800_eval_fn eval, void *ctx, uint8_t *out);

#endif
