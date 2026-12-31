// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.2s && %t.2s | FileCheck %s
// RUN: talos -O3 --vpi=read %s -o %t.vpir && %t.vpir | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.vpif && %t.vpif | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.dbg && %t.dbg | FileCheck %s

// IEEE 1800-2023 21.2.3: a long heterogeneous $monitor list grouped into
// chunked unpacked-struct storage compares and reports every distinct type
// kind (2-state/4-state <=64, >64, >128 bits, floats, strings, class handles,
// packed/unpacked arrays, structs, and unions) accurately.
module top;
  class C;
    int id;
    function new(int i); id = i; endfunction
  endclass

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

  bit [63:0] b64 = 0;
  bit [64:0] b65 = 0;
  bit [128:0] b129 = 0;
  bit [143:0] b144 = 0;
  logic [63:0] l64 = 0;
  logic [64:0] l65 = 0;
  logic [128:0] l129 = 0;
  logic [143:0] l144 = 0;
  shortreal sr = 0.0;
  real r = 0.0;
  string s = "a";
  C obj = null;
  parr2_t pa2 = 0;
  parr4_wide_t pa4w = 0;
  pstruct2_t ps2 = 0;
  pstruct4_wide_t ps4w = 0;
  punion2_t pu2 = 0;
  punion4_wide_t pu4w = 0;
  int ua2[2] = '{0, 0};
  logic [71:0] ua4w[2] = '{0, 0};
  ustruct2_t us2 = '{0, 0};
  ustruct4_wide_t us4w = '{0, 0};
  uunion_t uu;
  uunion_tagged_t uut;

  initial begin
    uu.a = 0;
    uut = tagged a 0;
    $monitor("%0d:%0h,%0h,%0h,%0h,%0h,%0h,%0h,%0h,%.1f,%.1f,%s,%0d,%0h,%0h,%0h,%0h,%0h,%0h,%0d,%0h,%0d,%0h,%0d,%0p",
             $time, b64, b65, b129, b144, l64, l65, l129, l144, sr, r, s,
             obj != null, pa2, pa4w, ps2, ps4w, pu2, pu4w,
             ua2[1], ua4w[1], us2.b, us4w.a, uu.a, uut);
    #1 b65 = 65'h1_0000_0000_0000_0001;
    #1 b65 = 65'h1_0000_0000_0000_0001; // unchanged: silent
    #1 b144 = 144'h1_0000_0000_0000_0000_0000_0000_0000_0002;
    #1 l129 = 129'h1_0000_0000_0000_0000_0000_0000_0000_0003;
    #1 sr = 1.5;
    #1 r = 2.5;
    #1 s = "bb";
    #1 obj = new(7);
    #1 pa4w[2] = 48'h5;
    #1 ps4w.a = 64'h6;
    #1 pu4w.a = 136'h7;
    #1 ua4w[1] = 72'h8;
    #1 us4w.a = 72'h9;
    #1 uu.a = 10;
    #1 uut = tagged b 16'h11;
    #1 $finish(0);
  end
endmodule

// CHECK: {{^}}0:0,0,0,0,0,0,0,0,0.0,0.0,a,0,0,0,0,0,0,0,0,0,0,0,0,'{a:0}{{$}}
// CHECK-NEXT: {{^}}1:0,10000000000000001,0,0,0,0,0,0,0.0,0.0,a,0,0,0,0,0,0,0,0,0,0,0,0,'{a:0}{{$}}
// CHECK-NEXT: {{^}}3:0,10000000000000001,0,100000000000000000000000000000002,0,0,0,0,0.0,0.0,a,0,0,0,0,0,0,0,0,0,0,0,0,'{a:0}{{$}}
// CHECK-NEXT: {{^}}4:0,10000000000000001,0,100000000000000000000000000000002,0,0,100000000000000000000000000000003,0,0.0,0.0,a,0,0,0,0,0,0,0,0,0,0,0,0,'{a:0}{{$}}
// CHECK-NEXT: {{^}}5:0,10000000000000001,0,100000000000000000000000000000002,0,0,100000000000000000000000000000003,0,1.5,0.0,a,0,0,0,0,0,0,0,0,0,0,0,0,'{a:0}{{$}}
// CHECK-NEXT: {{^}}6:0,10000000000000001,0,100000000000000000000000000000002,0,0,100000000000000000000000000000003,0,1.5,2.5,a,0,0,0,0,0,0,0,0,0,0,0,0,'{a:0}{{$}}
// CHECK-NEXT: {{^}}7:0,10000000000000001,0,100000000000000000000000000000002,0,0,100000000000000000000000000000003,0,1.5,2.5,bb,0,0,0,0,0,0,0,0,0,0,0,0,'{a:0}{{$}}
// CHECK-NEXT: {{^}}8:0,10000000000000001,0,100000000000000000000000000000002,0,0,100000000000000000000000000000003,0,1.5,2.5,bb,1,0,0,0,0,0,0,0,0,0,0,0,'{a:0}{{$}}
// CHECK-NEXT: {{^}}9:0,10000000000000001,0,100000000000000000000000000000002,0,0,100000000000000000000000000000003,0,1.5,2.5,bb,1,0,5000000000000000000000000,0,0,0,0,0,0,0,0,0,'{a:0}{{$}}
// CHECK-NEXT: {{^}}10:0,10000000000000001,0,100000000000000000000000000000002,0,0,100000000000000000000000000000003,0,1.5,2.5,bb,1,0,5000000000000000000000000,0,6000000000000000000,0,0,0,0,0,0,0,'{a:0}{{$}}
// CHECK-NEXT: {{^}}11:0,10000000000000001,0,100000000000000000000000000000002,0,0,100000000000000000000000000000003,0,1.5,2.5,bb,1,0,5000000000000000000000000,0,6000000000000000000,0,7,0,0,0,0,0,'{a:0}{{$}}
// CHECK-NEXT: {{^}}12:0,10000000000000001,0,100000000000000000000000000000002,0,0,100000000000000000000000000000003,0,1.5,2.5,bb,1,0,5000000000000000000000000,0,6000000000000000000,0,7,0,8,0,0,0,'{a:0}{{$}}
// CHECK-NEXT: {{^}}13:0,10000000000000001,0,100000000000000000000000000000002,0,0,100000000000000000000000000000003,0,1.5,2.5,bb,1,0,5000000000000000000000000,0,6000000000000000000,0,7,0,8,0,9,0,'{a:0}{{$}}
// CHECK-NEXT: {{^}}14:0,10000000000000001,0,100000000000000000000000000000002,0,0,100000000000000000000000000000003,0,1.5,2.5,bb,1,0,5000000000000000000000000,0,6000000000000000000,0,7,0,8,0,9,10,'{a:0}{{$}}
// CHECK-NEXT: {{^}}15:0,10000000000000001,0,100000000000000000000000000000002,0,0,100000000000000000000000000000003,0,1.5,2.5,bb,1,0,5000000000000000000000000,0,6000000000000000000,0,7,0,8,0,9,10,'{b:17}{{$}}
// CHECK-NOT: {{.}}
