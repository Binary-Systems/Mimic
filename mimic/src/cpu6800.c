/* cpu6800.c — Motorola 6800 interpreter.
 * Inherent, immediate, direct, extended, and indexed-X.
 * Reset vector is FFFE. IRQ FFF8, SWI FFFA, NMI FFFC.
 * Registers live in the shared cpu_t: A, B, X, S as SP, PC, CC.
 * CC bits 7 and 6 stay set. HINZVC match the 6809 low bits.
 */

#include "cpu.h"

static int wai_waiting;

static void cc6800(void)
{
    cpu.cc = (uint8_t)((cpu.cc | 0xC0) & 0xFF);
}

static void nz8(uint8_t v)
{
    cc_clear(CC_N | CC_Z);
    if (v & 0x80) cc_set(CC_N);
    if (v == 0) cc_set(CC_Z);
    cc6800();
}

static void nz16(uint16_t v)
{
    cc_clear(CC_N | CC_Z);
    if (v & 0x8000) cc_set(CC_N);
    if (v == 0) cc_set(CC_Z);
    cc6800();
}

/* 6800 SP points at the next free byte. Push stores then decrements.
 * Pull increments then loads. */
static void push8(uint8_t v)
{
    cpu_write8(cpu.s, v);
    cpu.s--;
}

static uint8_t pull8(void)
{
    cpu.s++;
    return cpu_read8(cpu.s);
}

static void push16(uint16_t v)
{
    push8((uint8_t)v);
    push8((uint8_t)(v >> 8));
}

static uint16_t pull16(void)
{
    uint16_t hi = pull8();
    uint16_t lo = pull8();
    return (uint16_t)((hi << 8) | lo);
}

static uint8_t fetch(void) { return cpu_read8(cpu.pc++); }

static uint16_t fetch16(void)
{
    uint16_t v = cpu_read16(cpu.pc);
    cpu.pc = (uint16_t)(cpu.pc + 2);
    return v;
}

static void stack_int(void)
{
    push16(cpu.pc);
    push16(cpu.x);
    push8(cpu.d.ab.a);
    push8(cpu.d.ab.b);
    push8(cpu.cc);
}

static int service(void)
{
    if (cpu_nmi_take()) {
        if (!wai_waiting) stack_int();
        wai_waiting = 0;
        cc_set(CC_I);
        cc6800();
        cpu.pc = cpu_read16(0xFFFC);
        return 1;
    }
    if (cpu_irq_asserted() && !cc_test(CC_I)) {
        if (!wai_waiting) stack_int();
        wai_waiting = 0;
        cc_set(CC_I);
        cc6800();
        cpu.pc = cpu_read16(0xFFF8);
        return 1;
    }
    return 0;
}

void cpu6800_reset(void)
{
    wai_waiting = 0;
}

static void add8(uint8_t *r, uint8_t m, int with_c)
{
    uint8_t a = *r;
    unsigned cin = (with_c && cc_test(CC_C)) ? 1u : 0u;
    unsigned t = (unsigned)a + m + cin;
    cc_clear(CC_C | CC_H | CC_V | CC_N | CC_Z);
    if (((a & 0x0F) + (m & 0x0F) + cin) > 0x0F) cc_set(CC_H);
    if (t & 0x100u) cc_set(CC_C);
    if ((~(a ^ m) & (a ^ (uint8_t)t) & 0x80)) cc_set(CC_V);
    *r = (uint8_t)t;
    nz8(*r);
}

static void sub8(uint8_t *r, uint8_t m, int with_c)
{
    uint8_t a = *r;
    unsigned cin = (with_c && cc_test(CC_C)) ? 1u : 0u;
    unsigned t = (unsigned)a - m - cin;
    /* 6800 SUB/SBC/CMP leave H unchanged. */
    cc_clear(CC_C | CC_V | CC_N | CC_Z);
    if (t & 0x100u) cc_set(CC_C);
    if (((a ^ m) & (a ^ (uint8_t)t) & 0x80)) cc_set(CC_V);
    *r = (uint8_t)t;
    nz8(*r);
}

static void cmp8(uint8_t a, uint8_t m)
{
    uint8_t tmp = a;
    sub8(&tmp, m, 0);
}

static int bra(unsigned op)
{
    int n = cc_test(CC_N), z = cc_test(CC_Z), v = cc_test(CC_V), c = cc_test(CC_C);
    switch (op & 0xF) {
    case 0x0: return 1;
    case 0x2: return !(c || z);
    case 0x3: return c || z;
    case 0x4: return !c;
    case 0x5: return c;
    case 0x6: return !z;
    case 0x7: return z;
    case 0x8: return !v;
    case 0x9: return v;
    case 0xA: return !n;
    case 0xB: return n;
    case 0xC: return n == v;
    case 0xD: return n != v;
    case 0xE: return (n == v) && !z;
    case 0xF: return (n != v) || z;
    default: return 0;
    }
}

static void logic_nz(uint8_t v)
{
    cc_clear(CC_V);
    nz8(v);
}

static void rmw(int which, uint16_t ea, int is_a, int is_b)
{
    uint8_t m = is_a ? cpu.d.ab.a : is_b ? cpu.d.ab.b : cpu_read8(ea);
    switch (which) {
    case 0x0: { /* NEG */
        uint8_t r = (uint8_t)(0 - m);
        cc_clear(CC_C | CC_V);
        if (m) cc_set(CC_C);
        if (m == 0x80) cc_set(CC_V);
        m = r;
        nz8(m);
        break;
    }
    case 0x3: /* COM */
        m = (uint8_t)~m;
        cc_set(CC_C);
        cc_clear(CC_V);
        nz8(m);
        break;
    case 0x4: { /* LSR */
        int c = m & 1;
        m >>= 1;
        if (c) cc_set(CC_C); else cc_clear(CC_C);
        cc_clear(CC_N);
        if (m == 0) cc_set(CC_Z); else cc_clear(CC_Z);
        /* V = N xor C after the shift. N is clear, so V follows C. */
        if (c) cc_set(CC_V); else cc_clear(CC_V);
        cc6800();
        break;
    }
    case 0x6: { /* ROR */
        int old = cc_test(CC_C);
        int c = m & 1;
        m = (uint8_t)((m >> 1) | (old ? 0x80 : 0));
        if (c) cc_set(CC_C); else cc_clear(CC_C);
        nz8(m);
        if (cc_test(CC_N) != cc_test(CC_C)) cc_set(CC_V); else cc_clear(CC_V);
        break;
    }
    case 0x7: { /* ASR */
        int c = m & 1;
        m = (uint8_t)((int8_t)m >> 1);
        if (c) cc_set(CC_C); else cc_clear(CC_C);
        nz8(m);
        if (cc_test(CC_N) != cc_test(CC_C)) cc_set(CC_V); else cc_clear(CC_V);
        break;
    }
    case 0x8: { /* ASL */
        int c = (m & 0x80) != 0;
        int v = ((m & 0xC0) == 0xC0) || ((m & 0xC0) == 0x00);
        /* V is bit7 xor bit6 of the original. */
        v = ((m ^ (m << 1)) & 0x80) != 0;
        (void)v;
        if (((m & 0x80) != 0) ^ ((m & 0x40) != 0)) cc_set(CC_V); else cc_clear(CC_V);
        m = (uint8_t)(m << 1);
        if (c) cc_set(CC_C); else cc_clear(CC_C);
        nz8(m);
        break;
    }
    case 0x9: { /* ROL */
        int old = cc_test(CC_C);
        int c = (m & 0x80) != 0;
        if (((m & 0x80) != 0) ^ ((m & 0x40) != 0)) cc_set(CC_V); else cc_clear(CC_V);
        m = (uint8_t)((m << 1) | (old ? 1 : 0));
        if (c) cc_set(CC_C); else cc_clear(CC_C);
        nz8(m);
        break;
    }
    case 0xA: /* DEC */
        if (m == 0x80) cc_set(CC_V); else cc_clear(CC_V);
        m = (uint8_t)(m - 1);
        nz8(m);
        break;
    case 0xC: /* INC */
        if (m == 0x7F) cc_set(CC_V); else cc_clear(CC_V);
        m = (uint8_t)(m + 1);
        nz8(m);
        break;
    case 0xD: /* TST */
        cc_clear(CC_V | CC_C);
        nz8(m);
        return;
    case 0xF: /* CLR */
        m = 0;
        cc_clear(CC_N | CC_V | CC_C);
        cc_set(CC_Z);
        cc6800();
        break;
    default:
        cpu.halted = true;
        cpu.stop_code = 2;
        return;
    }
    if (is_a) cpu.d.ab.a = m;
    else if (is_b) cpu.d.ab.b = m;
    else cpu_write8(ea, m);
}

static void alu_a(int op, uint8_t m, int store)
{
    uint8_t *a = &cpu.d.ab.a;
    switch (op & 0xF) {
    case 0x0: sub8(a, m, 0); break;
    case 0x1: cmp8(*a, m); break;
    case 0x2: sub8(a, m, 1); break;
    case 0x4: *a &= m; logic_nz(*a); break;
    case 0x5: logic_nz((uint8_t)(*a & m)); break;
    case 0x6: *a = m; logic_nz(*a); break;
    case 0x7:
        if (store) { cpu_write8(0, 0); } /* replaced by caller */
        break;
    case 0x8: *a ^= m; logic_nz(*a); break;
    case 0x9: add8(a, m, 1); break;
    case 0xA: *a |= m; logic_nz(*a); break;
    case 0xB: add8(a, m, 0); break;
    default:
        cpu.halted = true;
        cpu.stop_code = 2;
        break;
    }
}

static void alu_b(int op, uint8_t m)
{
    uint8_t *b = &cpu.d.ab.b;
    switch (op & 0xF) {
    case 0x0: sub8(b, m, 0); break;
    case 0x1: cmp8(*b, m); break;
    case 0x2: sub8(b, m, 1); break;
    case 0x4: *b &= m; logic_nz(*b); break;
    case 0x5: logic_nz((uint8_t)(*b & m)); break;
    case 0x6: *b = m; logic_nz(*b); break;
    case 0x8: *b ^= m; logic_nz(*b); break;
    case 0x9: add8(b, m, 1); break;
    case 0xA: *b |= m; logic_nz(*b); break;
    case 0xB: add8(b, m, 0); break;
    default:
        cpu.halted = true;
        cpu.stop_code = 2;
        break;
    }
}

static void cpx(uint16_t m)
{
    /* 6800 CPX compares the two bytes separately. N and V come from the
     * high-byte subtract only, Z is set when both bytes match, and C is
     * left unchanged. */
    uint8_t xh = (uint8_t)(cpu.x >> 8);
    uint8_t xl = (uint8_t)cpu.x;
    uint8_t mh = (uint8_t)(m >> 8);
    uint8_t ml = (uint8_t)m;
    uint8_t rh = (uint8_t)(xh - mh);
    uint8_t rl = (uint8_t)(xl - ml);
    cc_clear(CC_V | CC_N | CC_Z);
    if (rh & 0x80) cc_set(CC_N);
    if (rh == 0 && rl == 0) cc_set(CC_Z);
    if (((xh ^ mh) & (xh ^ rh) & 0x80)) cc_set(CC_V);
    cc6800();
}

static void ldx(uint16_t m)
{
    cpu.x = m;
    cc_clear(CC_V);
    nz16(m);
}

static void stx(uint16_t ea)
{
    cpu_write16(ea, cpu.x);
    cc_clear(CC_V);
    nz16(cpu.x);
}

static void lds(uint16_t m)
{
    cpu.s = m;
    cc_clear(CC_V);
    nz16(m);
}

static void sts(uint16_t ea)
{
    cpu_write16(ea, cpu.s);
    cc_clear(CC_V);
    nz16(cpu.s);
}

static void illegal(void)
{
    cpu.halted = true;
    cpu.stop_code = 2;
}

static int cpu_step_6800_once(void)
{
    uint8_t op;
    if (cpu.halted) return 0;
    if (service()) return 12;
    if (wai_waiting) return 2;

    op = fetch();

    if (op >= 0x20 && op <= 0x2F && op != 0x21) {
        int8_t off = (int8_t)fetch();
        if (bra(op)) cpu.pc = (uint16_t)(cpu.pc + off);
        cc6800();
        return 4;
    }

    if ((op & 0xF0) == 0x40 || (op & 0xF0) == 0x50) {
        int is_a = (op & 0xF0) == 0x40;
        rmw(op & 0xF, 0, is_a, !is_a);
        return 2;
    }
    if ((op & 0xF0) == 0x60 || (op & 0xF0) == 0x70) {
        uint16_t ea;
        if (op == 0x6E || op == 0x7E) {
            if ((op & 0xF0) == 0x60) ea = (uint16_t)(cpu.x + fetch());
            else ea = fetch16();
            cpu.pc = ea;
            return 4;
        }
        if ((op & 0xF0) == 0x60) ea = (uint16_t)(cpu.x + fetch());
        else ea = fetch16();
        rmw(op & 0xF, ea, 0, 0);
        return 6;
    }

    if ((op & 0xF0) == 0x80 || (op & 0xF0) == 0x90 ||
        (op & 0xF0) == 0xA0 || (op & 0xF0) == 0xB0) {
        uint16_t ea = 0;
        uint8_t m = 0;
        int page = op & 0xF0;
        int low = op & 0xF;
        if (page == 0x80) {
            if (low == 0xD) { /* BSR */
                int8_t off = (int8_t)fetch();
                push16(cpu.pc);
                cpu.pc = (uint16_t)(cpu.pc + off);
                return 8;
            }
            if (low == 0xC || low == 0xE) {
                uint16_t w = fetch16();
                if (low == 0xC) cpx(w);
                else lds(w);
                return 3;
            }
            if (low == 0x3 || low == 0x7 || low == 0xF) { illegal(); return 1; }
            m = fetch();
            if (low == 0x7) { illegal(); return 1; }
            alu_a(op, m, 0);
            return 2;
        }
        if (page == 0x90) ea = fetch();
        else if (page == 0xA0) ea = (uint16_t)(cpu.x + fetch());
        else ea = fetch16();
        if (low == 0xD && page != 0x90) { /* JSR idx/ext. Direct has no JSR. */
            if (page == 0x90) { illegal(); return 1; }
            push16(cpu.pc);
            cpu.pc = ea;
            return 8;
        }
        if (low == 0xC) { cpx(cpu_read16(ea)); return 5; }
        if (low == 0xE) { lds(cpu_read16(ea)); return 5; }
        if (low == 0xF) { sts(ea); return 5; }
        if (low == 0x7) {
            cpu_write8(ea, cpu.d.ab.a);
            logic_nz(cpu.d.ab.a);
            return 4;
        }
        if (low == 0x3 || low == 0xD) { illegal(); return 1; }
        m = cpu_read8(ea);
        alu_a(op, m, 1);
        return 4;
    }

    if ((op & 0xF0) == 0xC0 || (op & 0xF0) == 0xD0 ||
        (op & 0xF0) == 0xE0 || (op & 0xF0) == 0xF0) {
        uint16_t ea = 0;
        int page = op & 0xF0;
        int low = op & 0xF;
        if (page == 0xC0) {
            if (low == 0xE) { ldx(fetch16()); return 3; }
            if (low == 0x3 || low == 0x7 || low == 0xC || low == 0xD || low == 0xF) {
                illegal(); return 1;
            }
            alu_b(op, fetch());
            return 2;
        }
        if (page == 0xD0) ea = fetch();
        else if (page == 0xE0) ea = (uint16_t)(cpu.x + fetch());
        else ea = fetch16();
        if (low == 0xE) { ldx(cpu_read16(ea)); return 5; }
        if (low == 0xF) { stx(ea); return 5; }
        if (low == 0x7) {
            cpu_write8(ea, cpu.d.ab.b);
            logic_nz(cpu.d.ab.b);
            return 4;
        }
        if (low == 0x3 || low == 0xC || low == 0xD) { illegal(); return 1; }
        alu_b(op, cpu_read8(ea));
        return 4;
    }

    switch (op) {
    case 0x01: return 2; /* NOP */
    case 0x06: cpu.cc = (uint8_t)(cpu.d.ab.a | 0xC0); return 2; /* TAP */
    case 0x07: cpu.d.ab.a = cpu.cc; return 2; /* TPA */
    case 0x08: /* INX */
        cpu.x++;
        if (cpu.x == 0) cc_set(CC_Z); else cc_clear(CC_Z);
        cc6800();
        return 4;
    case 0x09: /* DEX */
        cpu.x--;
        if (cpu.x == 0) cc_set(CC_Z); else cc_clear(CC_Z);
        cc6800();
        return 4;
    case 0x0A: cc_clear(CC_V); cc6800(); return 2; /* CLV */
    case 0x0B: cc_set(CC_V); cc6800(); return 2; /* SEV */
    case 0x0C: cc_clear(CC_C); cc6800(); return 2; /* CLC */
    case 0x0D: cc_set(CC_C); cc6800(); return 2; /* SEC */
    case 0x0E: cc_clear(CC_I); cc6800(); return 2; /* CLI */
    case 0x0F: cc_set(CC_I); cc6800(); return 2; /* SEI */
    case 0x10: sub8(&cpu.d.ab.a, cpu.d.ab.b, 0); return 2; /* SBA */
    case 0x11: cmp8(cpu.d.ab.a, cpu.d.ab.b); return 2; /* CBA */
    case 0x16: /* TAB */
        cpu.d.ab.b = cpu.d.ab.a;
        logic_nz(cpu.d.ab.b);
        return 2;
    case 0x17: /* TBA */
        cpu.d.ab.a = cpu.d.ab.b;
        logic_nz(cpu.d.ab.a);
        return 2;
    case 0x19: { /* DAA */
        uint8_t a = cpu.d.ab.a;
        uint8_t correction = 0;
        int c = cc_test(CC_C);
        if ((a & 0x0F) > 9 || cc_test(CC_H)) correction |= 0x06;
        if (a > 0x99 || c) { correction |= 0x60; cc_set(CC_C); }
        a = (uint8_t)(a + correction);
        cpu.d.ab.a = a;
        nz8(a);
        return 2;
    }
    case 0x1B: add8(&cpu.d.ab.a, cpu.d.ab.b, 0); return 2; /* ABA */
    case 0x30: cpu.x = (uint16_t)(cpu.s + 1); return 4; /* TSX */
    case 0x31: cpu.s++; return 4; /* INS */
    case 0x32: cpu.d.ab.a = pull8(); return 4; /* PULA */
    case 0x33: cpu.d.ab.b = pull8(); return 4; /* PULB */
    case 0x34: cpu.s--; return 4; /* DES */
    case 0x35: cpu.s = (uint16_t)(cpu.x - 1); return 4; /* TXS */
    case 0x36: push8(cpu.d.ab.a); return 4; /* PSHA */
    case 0x37: push8(cpu.d.ab.b); return 4; /* PSHB */
    case 0x39: cpu.pc = pull16(); return 5; /* RTS */
    case 0x3B: /* RTI */
        cpu.cc = (uint8_t)(pull8() | 0xC0);
        cpu.d.ab.b = pull8();
        cpu.d.ab.a = pull8();
        cpu.x = pull16();
        cpu.pc = pull16();
        return 10;
    case 0x3E: /* WAI stacks the registers and waits for IRQ or NMI. */
        stack_int();
        wai_waiting = 1;
        return 9;
    case 0x3F: /* SWI */
        stack_int();
        cc_set(CC_I);
        cc6800();
        cpu.pc = cpu_read16(0xFFFA);
        return 12;
    default:
        illegal();
        return 1;
    }
}

int cpu_step_6800(void)
{
    int cycles = cpu_step_6800_once();
    /* Host keyboard and field-sync polls use this count. A 6800 step
     * that leaves it unchanged never reads another key after boot. */
    if (cycles > 0) cpu.total_cycles += (uint64_t)cycles;
    return cycles;
}
