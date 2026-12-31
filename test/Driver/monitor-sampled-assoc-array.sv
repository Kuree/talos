// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.two && %t.two | FileCheck %s
// RUN: talos -O3 --vpi=read %s -o %t.vpir && %t.vpir | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.vpif && %t.vpif | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.dbg && %t.dbg | FileCheck %s

// IEEE 1800-2023 16.5.1, 21.2.3: $sampled of an associative array, its
// elements, wide values, and nested maps reports the updated Preponed value in
// the following time step without losing lines or evaluating on idle steps.
module top;
  int m[int] = '{1: 10};
  int m2[int] = '{1: 10};
  bit [128:0] wm[int] = '{1: 0};
  int nested[$][int] = '{'{1: 10}};
  typedef struct { int m[int]; } Wrap;
  Wrap st;

  initial begin
    st.m[1] = 10;
    #1 $monitor("%0d %0d %p %0h %p %0d", $time, $sampled(m[1]), $sampled(m2),
                $sampled(wm[1]), $sampled(nested), $sampled(st.m[1]));
    #1;
    #1 m[1] = 20;
    #1;
    #1 m2.delete(1); m2[2] = 10;
    #1;
    #1 m2 = '{2: 30};
    #1;
    #1 wm[1][128] = 1'b1;
    #1;
    #1 nested[0][1] = 20;
    #1;
    #1 st.m[1] = 25;
    #1;
    #1 m.delete(1);
    #1;
    #1 $finish(0);
  end
endmodule

// CHECK: {{^}}1 10 '{1:10} 0 '{'{1:10}} 10{{$}}
// CHECK-NEXT: {{^}}4 20 '{1:10} 0 '{'{1:10}} 10{{$}}
// CHECK-NEXT: {{^}}6 20 '{2:10} 0 '{'{1:10}} 10{{$}}
// CHECK-NEXT: {{^}}8 20 '{2:30} 0 '{'{1:10}} 10{{$}}
// CHECK-NEXT: {{^}}10 20 '{2:30} 100000000000000000000000000000000 '{'{1:10}} 10{{$}}
// CHECK-NEXT: {{^}}12 20 '{2:30} 100000000000000000000000000000000 '{'{1:20}} 10{{$}}
// CHECK-NEXT: {{^}}14 20 '{2:30} 100000000000000000000000000000000 '{'{1:20}} 25{{$}}
// CHECK-NEXT: {{^}}16 0 '{2:30} 100000000000000000000000000000000 '{'{1:20}} 25{{$}}
// CHECK-NOT: {{.}}
