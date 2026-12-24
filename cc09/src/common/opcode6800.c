/* opcode6800.c — Motorola 6800 opcodes.
 * Inherent, immediate, direct, extended, and unsigned indexed-X.
 * 6809 spellings of the same instruction (LDA, STA, ORA) emit 6800 bytes.
 */

#include "opcode6800.h"

#include <ctype.h>
#include <string.h>
#include <strings.h>

typedef struct {
    const char *name;
    int inh, imm, dir, idx, ext, rel;
    int imm16;
} op6800_t;

#define N -1

static const op6800_t OPS[] = {
    {"NOP", 0x01, N, N, N, N, N, 0},
    {"TAP", 0x06, N, N, N, N, N, 0},
    {"TPA", 0x07, N, N, N, N, N, 0},
    {"INX", 0x08, N, N, N, N, N, 0},
    {"DEX", 0x09, N, N, N, N, N, 0},
    {"CLV", 0x0A, N, N, N, N, N, 0},
    {"SEV", 0x0B, N, N, N, N, N, 0},
    {"CLC", 0x0C, N, N, N, N, N, 0},
    {"SEC", 0x0D, N, N, N, N, N, 0},
    {"CLI", 0x0E, N, N, N, N, N, 0},
    {"SEI", 0x0F, N, N, N, N, N, 0},
    {"SBA", 0x10, N, N, N, N, N, 0},
    {"CBA", 0x11, N, N, N, N, N, 0},
    {"TAB", 0x16, N, N, N, N, N, 0},
    {"TBA", 0x17, N, N, N, N, N, 0},
    {"DAA", 0x19, N, N, N, N, N, 0},
    {"ABA", 0x1B, N, N, N, N, N, 0},
    {"BRA", N, N, N, N, N, 0x20, 0},
    {"BHI", N, N, N, N, N, 0x22, 0},
    {"BLS", N, N, N, N, N, 0x23, 0},
    {"BCC", N, N, N, N, N, 0x24, 0},
    {"BHS", N, N, N, N, N, 0x24, 0},
    {"BCS", N, N, N, N, N, 0x25, 0},
    {"BLO", N, N, N, N, N, 0x25, 0},
    {"BNE", N, N, N, N, N, 0x26, 0},
    {"BEQ", N, N, N, N, N, 0x27, 0},
    {"BVC", N, N, N, N, N, 0x28, 0},
    {"BVS", N, N, N, N, N, 0x29, 0},
    {"BPL", N, N, N, N, N, 0x2A, 0},
    {"BMI", N, N, N, N, N, 0x2B, 0},
    {"BGE", N, N, N, N, N, 0x2C, 0},
    {"BLT", N, N, N, N, N, 0x2D, 0},
    {"BGT", N, N, N, N, N, 0x2E, 0},
    {"BLE", N, N, N, N, N, 0x2F, 0},
    {"TSX", 0x30, N, N, N, N, N, 0},
    {"INS", 0x31, N, N, N, N, N, 0},
    {"PULA", 0x32, N, N, N, N, N, 0},
    {"PULB", 0x33, N, N, N, N, N, 0},
    {"DES", 0x34, N, N, N, N, N, 0},
    {"TXS", 0x35, N, N, N, N, N, 0},
    {"PSHA", 0x36, N, N, N, N, N, 0},
    {"PSHB", 0x37, N, N, N, N, N, 0},
    {"RTS", 0x39, N, N, N, N, N, 0},
    {"RTI", 0x3B, N, N, N, N, N, 0},
    {"WAI", 0x3E, N, N, N, N, N, 0},
    {"SWI", 0x3F, N, N, N, N, N, 0},
    {"NEGA", 0x40, N, N, N, N, N, 0},
    {"COMA", 0x43, N, N, N, N, N, 0},
    {"LSRA", 0x44, N, N, N, N, N, 0},
    {"RORA", 0x46, N, N, N, N, N, 0},
    {"ASRA", 0x47, N, N, N, N, N, 0},
    {"ASLA", 0x48, N, N, N, N, N, 0},
    {"LSLA", 0x48, N, N, N, N, N, 0},
    {"ROLA", 0x49, N, N, N, N, N, 0},
    {"DECA", 0x4A, N, N, N, N, N, 0},
    {"INCA", 0x4C, N, N, N, N, N, 0},
    {"TSTA", 0x4D, N, N, N, N, N, 0},
    {"CLRA", 0x4F, N, N, N, N, N, 0},
    {"NEGB", 0x50, N, N, N, N, N, 0},
    {"COMB", 0x53, N, N, N, N, N, 0},
    {"LSRB", 0x54, N, N, N, N, N, 0},
    {"RORB", 0x56, N, N, N, N, N, 0},
    {"ASRB", 0x57, N, N, N, N, N, 0},
    {"ASLB", 0x58, N, N, N, N, N, 0},
    {"LSLB", 0x58, N, N, N, N, N, 0},
    {"ROLB", 0x59, N, N, N, N, N, 0},
    {"DECB", 0x5A, N, N, N, N, N, 0},
    {"INCB", 0x5C, N, N, N, N, N, 0},
    {"TSTB", 0x5D, N, N, N, N, N, 0},
    {"CLRB", 0x5F, N, N, N, N, N, 0},
    {"NEG", N, N, N, 0x60, 0x70, N, 0},
    {"COM", N, N, N, 0x63, 0x73, N, 0},
    {"LSR", N, N, N, 0x64, 0x74, N, 0},
    {"ROR", N, N, N, 0x66, 0x76, N, 0},
    {"ASR", N, N, N, 0x67, 0x77, N, 0},
    {"ASL", N, N, N, 0x68, 0x78, N, 0},
    {"LSL", N, N, N, 0x68, 0x78, N, 0},
    {"ROL", N, N, N, 0x69, 0x79, N, 0},
    {"DEC", N, N, N, 0x6A, 0x7A, N, 0},
    {"INC", N, N, N, 0x6C, 0x7C, N, 0},
    {"TST", N, N, N, 0x6D, 0x7D, N, 0},
    {"JMP", N, N, N, 0x6E, 0x7E, N, 0},
    {"CLR", N, N, N, 0x6F, 0x7F, N, 0},
    {"SUBA", N, 0x80, 0x90, 0xA0, 0xB0, N, 0},
    {"CMPA", N, 0x81, 0x91, 0xA1, 0xB1, N, 0},
    {"SBCA", N, 0x82, 0x92, 0xA2, 0xB2, N, 0},
    {"ANDA", N, 0x84, 0x94, 0xA4, 0xB4, N, 0},
    {"BITA", N, 0x85, 0x95, 0xA5, 0xB5, N, 0},
    {"LDAA", N, 0x86, 0x96, 0xA6, 0xB6, N, 0},
    {"LDA",  N, 0x86, 0x96, 0xA6, 0xB6, N, 0},
    {"STAA", N, N, 0x97, 0xA7, 0xB7, N, 0},
    {"STA",  N, N, 0x97, 0xA7, 0xB7, N, 0},
    {"EORA", N, 0x88, 0x98, 0xA8, 0xB8, N, 0},
    {"ADCA", N, 0x89, 0x99, 0xA9, 0xB9, N, 0},
    {"ORAA", N, 0x8A, 0x9A, 0xAA, 0xBA, N, 0},
    {"ORA",  N, 0x8A, 0x9A, 0xAA, 0xBA, N, 0},
    {"ADDA", N, 0x8B, 0x9B, 0xAB, 0xBB, N, 0},
    {"CPX",  N, 0x8C, 0x9C, 0xAC, 0xBC, N, 1},
    {"BSR",  N, N, N, N, N, 0x8D, 0},
    {"JSR",  N, N, N, 0xAD, 0xBD, N, 0},
    {"LDS",  N, 0x8E, 0x9E, 0xAE, 0xBE, N, 1},
    {"STS",  N, N, 0x9F, 0xAF, 0xBF, N, 0},
    {"SUBB", N, 0xC0, 0xD0, 0xE0, 0xF0, N, 0},
    {"CMPB", N, 0xC1, 0xD1, 0xE1, 0xF1, N, 0},
    {"SBCB", N, 0xC2, 0xD2, 0xE2, 0xF2, N, 0},
    {"ANDB", N, 0xC4, 0xD4, 0xE4, 0xF4, N, 0},
    {"BITB", N, 0xC5, 0xD5, 0xE5, 0xF5, N, 0},
    {"LDAB", N, 0xC6, 0xD6, 0xE6, 0xF6, N, 0},
    {"LDB",  N, 0xC6, 0xD6, 0xE6, 0xF6, N, 0},
    {"STAB", N, N, 0xD7, 0xE7, 0xF7, N, 0},
    {"STB",  N, N, 0xD7, 0xE7, 0xF7, N, 0},
    {"EORB", N, 0xC8, 0xD8, 0xE8, 0xF8, N, 0},
    {"ADCB", N, 0xC9, 0xD9, 0xE9, 0xF9, N, 0},
    {"ORAB", N, 0xCA, 0xDA, 0xEA, 0xFA, N, 0},
    {"ORB",  N, 0xCA, 0xDA, 0xEA, 0xFA, N, 0},
    {"ADDB", N, 0xCB, 0xDB, 0xEB, 0xFB, N, 0},
    {"LDX",  N, 0xCE, 0xDE, 0xEE, 0xFE, N, 1},
    {"STX",  N, N, 0xDF, 0xEF, 0xFF, N, 0},
};

static const op6800_t *find_op(const char *name)
{
    size_t i;
    for (i = 0; i < sizeof OPS / sizeof OPS[0]; i++) {
        if (strcasecmp(OPS[i].name, name) == 0) return &OPS[i];
    }
    return NULL;
}

static const char *skip(const char *s)
{
    while (*s && isspace((unsigned char)*s)) s++;
    return s;
}

/* Copy the expression. A comma ends an indexed offset. Returns 0, 1, or -1. */
static int take_expr(const char *s, const char **end, op6800_eval_fn eval,
                     void *ctx, int *value)
{
    char buf[128];
    size_t n = 0;
    int rc;
    s = skip(s);
    while (*s && *s != ',' && !isspace((unsigned char)*s) && n + 1 < sizeof buf)
        buf[n++] = *s++;
    buf[n] = 0;
    while (*s && isspace((unsigned char)*s)) s++;
    *end = s;
    if (!buf[0]) return -1;
    rc = eval(buf, value, ctx);
    if (rc < 0) return -1;
    return rc;
}

static int indexed_off(const char *s, const char **expr_end)
{
    const char *comma = strrchr(s, ',');
    const char *p;
    if (!comma) return 0;
    p = skip(comma + 1);
    if (toupper((unsigned char)p[0]) != 'X') return 0;
    p++;
    p = skip(p);
    if (*p) return 0;
    *expr_end = comma;
    return 1;
}

static int put16(uint8_t *out, int opc, int v)
{
    out[0] = (uint8_t)opc;
    out[1] = (uint8_t)((v >> 8) & 0xFF);
    out[2] = (uint8_t)(v & 0xFF);
    return 3;
}

int op6800_encode(const char *mnem, const char *operand, int pc,
                  op6800_eval_fn eval, void *ctx, uint8_t *out)
{
    const op6800_t *op;
    const char *s;
    char name[16];
    size_t i = 0;

    if (!mnem || !eval || !out) return -1;
    while (mnem[i] && i + 1 < sizeof name) {
        name[i] = (char)toupper((unsigned char)mnem[i]);
        i++;
    }
    name[i] = 0;
    /* PSH A / PUL B carry the register in the operand. */
    s = operand ? skip(operand) : "";
    if ((strcmp(name, "PSH") == 0 || strcmp(name, "PUL") == 0) &&
        (s[0] == 'A' || s[0] == 'a' || s[0] == 'B' || s[0] == 'b') &&
        (s[1] == 0 || isspace((unsigned char)s[1]))) {
        int b = (s[0] == 'B' || s[0] == 'b');
        if (name[2] == 'H') out[0] = (uint8_t)(b ? 0x37 : 0x36);
        else out[0] = (uint8_t)(b ? 0x33 : 0x32);
        return 1;
    }
    op = find_op(name);
    if (!op) return -1;
    if (!*s) {
        if (op->inh < 0) return -1;
        out[0] = (uint8_t)op->inh;
        return 1;
    }
    if (*s == '#') {
        int v = 0, rc;
        const char *end = NULL;
        if (op->imm < 0) return -1;
        rc = take_expr(s + 1, &end, eval, ctx, &v);
        if (rc < 0 || (end && *end)) return -1;
        if (op->imm16) {
            if (rc == 1) v = 0;
            return put16(out, op->imm, v);
        }
        if (rc == 0 && (v & ~0xFF)) return -1;
        out[0] = (uint8_t)op->imm;
        out[1] = (uint8_t)(v & 0xFF);
        return 2;
    }
    {
        const char *comma = NULL;
        if (indexed_off(s, &comma)) {
            int v = 0, rc;
            const char *end = NULL;
            if (op->idx < 0) return -1;
            if (comma == s || skip(s) == comma) {
                out[0] = (uint8_t)op->idx;
                out[1] = 0;
                return 2;
            }
            rc = take_expr(s, &end, eval, ctx, &v);
            if (rc < 0 || end != comma) return -1;
            if (rc == 0 && (v < 0 || v > 255)) return -1;
            out[0] = (uint8_t)op->idx;
            out[1] = (uint8_t)(v & 0xFF);
            return 2;
        }
    }
    if (*s == '<' || *s == '>') {
        int force_ext = (*s == '>');
        int v = 0, rc;
        const char *end = NULL;
        int opc = force_ext ? op->ext : op->dir;
        if (opc < 0) return -1;
        rc = take_expr(s + 1, &end, eval, ctx, &v);
        if (rc < 0 || (end && *end)) return -1;
        if (rc == 1) v = 0;
        if (force_ext) return put16(out, opc, v);
        if (rc == 0 && (v & ~0xFF)) return -1;
        out[0] = (uint8_t)opc;
        out[1] = (uint8_t)(v & 0xFF);
        return 2;
    }
    if (op->rel >= 0) {
        int v = 0, rc, rel;
        const char *end = NULL;
        rc = take_expr(s, &end, eval, ctx, &v);
        if (rc < 0 || (end && *end)) return -1;
        rel = (rc == 1) ? 0 : (v - (pc + 2));
        if (rc == 0 && (rel < -128 || rel > 127)) return -1;
        out[0] = (uint8_t)op->rel;
        out[1] = (uint8_t)(rel & 0xFF);
        return 2;
    }
    {
        int v = 0, rc;
        const char *end = NULL;
        rc = take_expr(s, &end, eval, ctx, &v);
        if (rc < 0 || (end && *end)) return -1;
        /* A forward address has no stable size unless the source forces it. */
        if (rc == 1) return -1;
        if ((v & ~0xFF) == 0 && op->dir >= 0) {
            out[0] = (uint8_t)op->dir;
            out[1] = (uint8_t)v;
            return 2;
        }
        if (op->ext < 0) return -1;
        return put16(out, op->ext, v);
    }
}
