// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared %S/Inputs/gate-output-aggregate-net.c -I%resource_dir/include -o %t.so
// RUN: talos -O3 --vpi=read %s -sv_lib %t -o %t.exe
// RUN: %t.exe | FileCheck %s

// A primitive can drive a bit of a net that is an unpacked structure or union,
// and its output terminal shows what it drives there (IEEE 1800-2023 6.7.1,
// 37.35).

module top;
  typedef union {logic [2:0] a; logic [3:0] b[2];} word_t;
  typedef struct {logic x; word_t u; logic [4:0] y;} pair_t;
  logic d = 1, en = 1;
  wire pair_t p[1:0];
  wire word_t w;
  buf    g0(p[0].x, d);
  bufif1 g1(p[0].u.a[1], d, en);
  and    g2(p[1].u.b[1][2], d, en);
  not    g3(p[1].y[4], d);
  tranif1 g4(w.b[0][3], p[0].x, en);
  bufif0 g5(w.b[0][1], d, en);
  import "DPI-C" context function void terminals();

  initial repeat (3) begin
    #1 $display("%b %b %b %b %b", p[0].x, p[0].u.a, p[1].u.b[1], p[1].y,
                w.b[0]);
    terminals();
    if (d) d = 0; else en = 0;
  end
endmodule

// CHECK:      1 z1z z1zz 0zzzz 1zzz
// CHECK-NEXT: g0 1 g1 1 g2 1 g3 0 g5 z
// CHECK-NEXT: 0 z0z z0zz 1zzzz 0zzz
// CHECK-NEXT: g0 0 g1 0 g2 0 g3 1 g5 z
// CHECK-NEXT: 0 zzz z0zz 1zzzz zz0z
// CHECK-NEXT: g0 0 g1 z g2 0 g3 1 g5 0
