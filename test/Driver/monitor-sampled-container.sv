// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.two && %t.two | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.vpi && %t.vpi | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.dbg && %t.dbg | FileCheck %s

// IEEE 1800-2023 16.5.1, 21.2.3: $sampled of a queue, dynamic array,
// associative array, or string follows its source on a change and in the next
// time step, without evaluating during idle steps.
module top;
  int q[$];
  int d[] = '{1};
  int m[int] = '{1: 2};
  string s = "ab";
  int calls;
  function automatic int mark();
    $write("!");
    return 0;
  endfunction
  initial begin
    $monitor("%0d %0d %0d %0d %0d %p %0d", $time,
             $sampled(q.size()), $sampled(d[0]), $sampled(m[1]),
             $sampled(s.len()), $sampled(q), mark());
    #1;
    #1 q.push_back(4);
    #1;
    #1;
    #1 d[0] = 7; m[1] = 8; s = "abcd";
    #1;
    #1;
    #1 $finish(0);
  end
endmodule

// CHECK: {{^}}!0 0 1 2 2 '{} 0{{$}}
// CHECK-NEXT: {{^}}!!3 1 1 2 2 '{4} 0{{$}}
// CHECK-NEXT: {{^}}!!6 1 7 8 4 '{4} 0{{$}}
// CHECK-NOT: {{.}}
