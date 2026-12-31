// RUN: talos -O0 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// Both assignments see the first push when they start. The second push
// happens in the same time step, after both have started (4.9.2, 10.6).
module top;
  int q[$], a, b, na, nb;
  bit start, ready;
  function automatic int first();
    na++;
    return q.size();
  endfunction
  function automatic int second();
    nb++;
    return q.size();
  endfunction

  initial begin
    #1 q.push_back(1);
    start = 1;
    wait (ready);
    q.push_back(2);
  end

  initial begin
    wait (start);
    assign a = first();
    assign b = second();
    ready = 1;
    #1 $display("both %0d %0d %0d %0d", a, na, b, nb);
    // CHECK: both 2 2 2 2
    deassign a;
    q.push_back(3);
    #1 $display("one %0d %0d %0d %0d", a, na, b, nb);
    // CHECK-NEXT: one 2 2 3 3
    deassign b;
    q.delete();
    #1 $display("none %0d %0d %0d %0d", a, na, b, nb);
    // CHECK-NEXT: none 2 2 3 3
  end
endmodule
