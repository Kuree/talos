// RUN: talos -O3 -emit-sim %s | FileCheck %s

// IEEE 1800-2023 21.2.3: distinct-width and heterogeneous saved monitor values
// on long lists group into chunked unpacked-struct allocations instead of
// creating one loop-carried continuation operand per argument.
module top;
  typedef bit [1:0][15:0] parr2_t;
  typedef logic [2:0][47:0] parr4_wide_t;
  typedef struct packed { bit [7:0] a; bit [15:0] b; } pstruct2_t;
  typedef struct packed { logic [63:0] a; logic [71:0] b; } pstruct4_wide_t;
  typedef union packed { bit [31:0] a; bit [1:0][15:0] b; } punion2_t;
  typedef union packed { logic [135:0] a; logic [16:0][7:0] b; } punion4_wide_t;
  typedef struct { bit [15:0] a; int b; } ustruct2_t;
  typedef struct { logic [71:0] a; logic [63:0] b; } ustruct4_wide_t;
  typedef union { int a; bit [31:0] b; } uunion_t;
  typedef union tagged { int a; bit [15:0] b; } uunion_tagged_t;

  bit [63:0] b64;
  bit [64:0] b65;
  bit [128:0] b129;
  bit [143:0] b144;
  logic [63:0] l64;
  logic [64:0] l65;
  logic [128:0] l129;
  logic [143:0] l144;
  shortreal sr;
  real r;
  string s;
  parr2_t pa2;
  parr4_wide_t pa4w;
  pstruct2_t ps2;
  pstruct4_wide_t ps4w;
  punion2_t pu2;
  punion4_wide_t pu4w;
  int ua2[2];
  logic [71:0] ua4w[2];
  ustruct2_t us2;
  ustruct4_wide_t us4w;
  uunion_t uu;
  uunion_tagged_t uut;

  // CHECK-LABEL: simulation.func private @{{.*}}fork{{.*}} attributes {{{.*}}simulation.persistent_monitor
  // CHECK: simulation.ref.alloc %{{.*}} : !simulation.unpacked_struct<[
  // CHECK-SAME: type = i65
  // CHECK-SAME: type = i129
  // CHECK-SAME: type = i144
  // CHECK-SAME: type = !simulation.logic<64>
  // CHECK-SAME: type = !simulation.logic<65>
  // CHECK-SAME: type = !simulation.logic<129>
  // CHECK-SAME: type = f32
  // CHECK-SAME: type = f64
  // CHECK-SAME: type = !simulation.string
  // CHECK-SAME: !simulation.unpacked_union<{{.*}}isTagged = false>
  // CHECK-SAME: !simulation.unpacked_union<{{.*}}isTagged = true>
  // CHECK: simulation.ref.subelement %{{.*}}{{\[\[0\]\]}}
  // CHECK: simulation.suspend.observe %{{.*}}, %{{.*}} conditions 0
  initial begin
    $monitor("%0h %0h %0h %0h %0h %0h %0h %0h %.1f %.1f %s %0h %0h %0h %0h %0h %0h %p %p %p %p %p %p",
             b64, b65, b129, b144, l64, l65, l129, l144, sr, r, s,
             pa2, pa4w, ps2, ps4w, pu2, pu4w, ua2, ua4w, us2, us4w, uu, uut);
    #1 b65 = 1;
    #1 $finish(0);
  end
endmodule
