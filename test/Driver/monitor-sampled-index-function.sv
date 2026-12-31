// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.2s && %t.2s | FileCheck %s
// RUN: talos -O3 --vpi=read %s -o %t.vpir && %t.vpir | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.vpif && %t.vpif | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.dbg && %t.dbg | FileCheck %s

// IEEE 1800-2023 16.5.1, 21.2.3: $sampled of fixed arrays, containers,
// container struct/slice/nested elements indexed by a function call evaluates
// the function at the monitor evaluation and takes container/array values from
// the Preponed region, without mutating storage in the Postponed region.
module top;
  typedef struct { int f; int g; } pair_t;

  pair_t a[3] = '{'{10, 1}, '{10, 2}, '{30, 3}};
  pair_t q[$];
  pair_t m[int];
  logic [71:0] m4[int];
  int nested[int][int];
  bit [143:0] d[];
  int x = 0;

  function automatic int idx();
    return x;
  endfunction

  function automatic int read_q_field(int k);
    return $sampled(q[k].f);
  endfunction

  function automatic bit [143:0] read_d(int k);
    return $sampled(d[k]);
  endfunction

  initial begin
    q = '{'{10, 1}, '{20, 2}, '{30, 3}};
    m = '{0: '{10, 1}, 1: '{20, 2}, 2: '{30, 3}};
    m4 = '{0: 72'h11_0000_0000_0000_0001, 1: 72'h22_0000_0000_0000_0002,
           2: 72'h33_0000_0000_0000_0003};
    nested[0] = '{0: 100, 1: 200, 2: 300};
    d = '{144'h1, 144'h2, 144'h3};
    #1;
    $monitor("%0d %0d %0d %0d %0h %0d %0h %0d",
             $time,
             $sampled(a[idx()].f),
             read_q_field(idx()),
             $sampled(m[idx()].f),
             $sampled(m4[idx()][71:64]),
             $sampled(nested[0][idx()]),
             read_d(idx()),
             $sampled(idx()));
    #1 x = 1; a[1].f = 99;
    #1;
    #1 q[1].f = 88;
    #1;
    #1 m[1].f = 77;
    #1;
    #1 m4[1] = 72'h44_0000_0000_0000_0002;
    #1;
    #1 nested[0][1] = 222;
    #1;
    #1 d[1] = 144'h1_0000_0000_0000_0000_0000_0000_0000_0005;
    #1;
    #1 x = 2;
    #1 $finish(0);
  end
endmodule

// CHECK: {{^}}1 10 10 10 11 100 1 0{{$}}
// CHECK-NEXT: {{^}}2 10 20 20 22 200 2 1{{$}}
// CHECK-NEXT: {{^}}3 99 20 20 22 200 2 1{{$}}
// CHECK-NEXT: {{^}}5 99 88 20 22 200 2 1{{$}}
// CHECK-NEXT: {{^}}7 99 88 77 22 200 2 1{{$}}
// CHECK-NEXT: {{^}}9 99 88 77 44 200 2 1{{$}}
// CHECK-NEXT: {{^}}11 99 88 77 44 222 2 1{{$}}
// CHECK-NEXT: {{^}}13 99 88 77 44 222 100000000000000000000000000000005 1{{$}}
// CHECK-NEXT: {{^}}14 30 30 30 33 300 3 2{{$}}
// CHECK-NOT: {{.}}
