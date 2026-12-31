// RUN: talos -O0 %s -o %t.o0.exe && %t.o0.exe | FileCheck %s
// RUN: talos -O3 %s -o %t.o3.exe && %t.o3.exe | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.2s.exe && %t.2s.exe | FileCheck %s
// RUN: talos -O3 --vpi=read %s -o %t.vpir.exe && %t.vpir.exe | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.vpif.exe && %t.vpif.exe | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen.exe && %t.gen.exe | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc.exe && %t.bc.exe | FileCheck %s

// IEEE 1800-2023 6.12, 7.3, 9.4.2: nonblocking assignments to real, shortreal,
// and realtime variables (including unpacked structs, arrays, unions, and class
// properties) compare real values numerically rather than bitwise.

module top;
  typedef struct {
    real r;
    shortreal sr;
    int tag;
  } pair_t;

  typedef union {
    real r;
    longint i;
  } u_real_t;

  typedef union {
    longint i;
    real r;
  } u_int_t;

  class Holder;
    real r;
    shortreal sr;
    pair_t p;
  endclass

  real q;
  shortreal s;
  realtime rt;
  pair_t p;
  real arr[4], src[4];
  u_real_t ur, ur_src;
  u_int_t ui, ui_src;
  Holder h;
  int cq, cs, crt, cpr, cpsr, cpt, ca0, ca2, cur, cui, chr, chsr, chpr;

  always @(q) cq++;
  always @(s) cs++;
  always @(rt) crt++;
  always @(p.r) cpr++;
  always @(p.sr) cpsr++;
  always @(p.tag) cpt++;
  always @(arr[0]) ca0++;
  always @(arr[2]) ca2++;
  always @(ur.r) cur++;
  always @(ui.i) cui++;

  initial begin
    real qnan;
    shortreal sqnan;
    qnan = $bitstoreal(64'h7ff8_0000_0000_0001);
    sqnan = $bitstoshortreal(32'h7fc0_0001);
    h = new();
    fork
      forever @(h.r) chr++;
      forever @(h.sr) chsr++;
      forever @(h.p.r) chpr++;
    join_none

    // Signed-zero NBA commits sign bit without waking real waiters; a
    // co-assigned integer member and an integer union view still wake.
    #1;
    q <= -0.0;
    s <= -0.0;
    rt <= -0.0;
    p <= '{-0.0, -0.0, 1};
    src[0] = -0.0;
    src[2] = 0.0;
    arr <= src;
    ur_src.r = -0.0;
    ur <= ur_src;
    ui_src.i = 64'h8000_0000_0000_0000;
    ui <= ui_src;
    h.r <= -0.0;
    h.sr <= -0.0;
    h.p <= '{-0.0, -0.0, 0};
    #1 $display("neg0 %0d %0d %0d %0d %0d %0d %0d %0d %0d %0d %0d %0d %0d %016h %08h %016h",
                cq, cs, crt, cpr, cpsr, cpt, ca0, ca2, cur, cui, chr, chsr, chpr,
                $realtobits(q), $shortrealtobits(s), $realtobits(arr[0]));

    // Return to +0.0 generates no real change event.
    q <= 0.0;
    s <= 0.0;
    rt <= 0.0;
    p <= '{0.0, 0.0, 1};
    src[0] = 0.0;
    arr <= src;
    ur_src.r = 0.0;
    ur <= ur_src;
    h.r <= 0.0;
    h.sr <= 0.0;
    h.p <= '{0.0, 0.0, 0};
    #1 $display("pos0 %0d %0d %0d %0d %0d %0d %0d %0d %0d %0d %0d %0d %0d %016h %08h",
                cq, cs, crt, cpr, cpsr, cpt, ca0, ca2, cur, cui, chr, chsr, chpr,
                $realtobits(q), $shortrealtobits(s));

    // NaN transition raises an event; writing identical NaN bits raises again
    // for real views (including real union views) but not for integer union views.
    q <= qnan;
    s <= sqnan;
    rt <= qnan;
    p <= '{qnan, sqnan, 1};
    src[2] = qnan;
    arr <= src;
    ur_src.r = qnan;
    ur <= ur_src;
    ui_src.i = 64'h7ff8_0000_0000_0001;
    ui <= ui_src;
    h.r <= qnan;
    h.sr <= sqnan;
    h.p <= '{qnan, 0.0, 0};
    #1 $display("nan1 %0d %0d %0d %0d %0d %0d %0d %0d %0d %0d %0d %0d %0d",
                cq, cs, crt, cpr, cpsr, cpt, ca0, ca2, cur, cui, chr, chsr, chpr);

    q <= qnan;
    s <= sqnan;
    rt <= qnan;
    p <= '{qnan, sqnan, 1};
    arr <= src;
    ur <= ur_src;
    ui <= ui_src;
    h.r <= qnan;
    h.sr <= sqnan;
    h.p <= '{qnan, 0.0, 0};
    #1 $display("nan2 %0d %0d %0d %0d %0d %0d %0d %0d %0d %0d %0d %0d %0d",
                cq, cs, crt, cpr, cpsr, cpt, ca0, ca2, cur, cui, chr, chsr, chpr);

    // Identical finite value raises no event after changing from NaN.
    q <= 1.5;
    s <= 1.5;
    rt <= 1.5;
    p <= '{1.5, 1.5, 1};
    src[2] = 1.5;
    arr <= src;
    ur_src.r = 1.5;
    ur <= ur_src;
    h.r <= 1.5;
    h.sr <= 1.5;
    h.p <= '{1.5, 0.0, 0};
    #1;
    q <= 1.5;
    s <= 1.5;
    rt <= 1.5;
    p <= '{1.5, 1.5, 1};
    arr <= src;
    ur <= ur_src;
    h.r <= 1.5;
    h.sr <= 1.5;
    h.p <= '{1.5, 0.0, 0};
    #1 $display("same %0d %0d %0d %0d %0d %0d %0d %0d %0d %0d %0d %0d %0d",
                cq, cs, crt, cpr, cpsr, cpt, ca0, ca2, cur, cui, chr, chsr, chpr);

    disable fork;
    $finish(0);
  end
endmodule

// CHECK: neg0 0 0 0 0 0 1 0 0 0 1 0 0 0 8000000000000000 80000000 8000000000000000
// CHECK-NEXT: pos0 0 0 0 0 0 1 0 0 0 1 0 0 0 0000000000000000 00000000
// CHECK-NEXT: nan1 1 1 1 1 1 1 0 1 1 2 1 1 1
// CHECK-NEXT: nan2 2 2 2 2 2 1 0 2 2 2 2 2 2
// CHECK-NEXT: same 3 3 3 3 3 1 0 3 3 2 3 3 3
