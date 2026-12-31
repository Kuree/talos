// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=read %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t && %t | FileCheck %s

// $strobe and $monitor can call a function that passes an element of a queue or
// an associative array to a const ref argument. That changes no variable, also
// where the array has no such element yet (IEEE 1800-2023 4.4.2.9, 7.8.7,
// 13.5.2). The static arguments of a function keep their values too.
// CHECK: strobe 10 5
// CHECK-NEXT: 0 10 13 16
// CHECK-NEXT: 1 20 23 26
// CHECK-NEXT: 20 20 20 0
module top;
  int nested[int][$], none[int];
  function void step(bit keep, output int q[$], output int map[int]);
    if (keep) begin
      q[0] += 3;
      map[2] += 3;
    end
  endfunction
  function automatic int see(const ref int v);
    return v;
  endfunction
  function automatic int element();
    return see(nested[2][0]);
  endfunction
  function automatic int missing();
    int own[int];
    own[7] = 5;
    return see(own[7]) + see(none[3]) + see(own[1]);
  endfunction
  function automatic int from_queue();
    int q[$], m[int];
    step(1, q, m);
    return see(step.q[0]);
  endfunction
  function automatic int from_map();
    int q[$], m[int];
    step(1, q, m);
    return see(step.map[2]);
  endfunction
  initial begin
    nested[2] = '{10};
    step.q = '{10};
    step.map[2] = 10;
    $strobe("strobe %0d %0d", element(), missing());
    $monitor("%0d %0d %0d %0d", $time, element(), from_queue(), from_map());
    #1 nested[2][0] = 20;
    step.q[0] = 20;
    step.map[2] = 20;
    #1 $monitoroff;
    $display("%0d %0d %0d %0d", nested[2][0], step.q[0], step.map[2],
             none.size());
  end
endmodule
