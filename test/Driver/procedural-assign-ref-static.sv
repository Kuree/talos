// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// A ref static argument keeps naming its actual after the method returns
// (10.6.1, 13.5.2).
module top;
  int d, calls, q[$], r[$];
  function automatic int size(const ref int a[$]);
    calls++;
    return a.size();
  endfunction
  class Reader;
    task start(ref static int a[$]);
      assign d = size(a);
    endtask
  endclass
  Reader reader;

  initial begin
    reader = new;
    reader.start(q);
    #1 $display("start %0d %0d", d, calls);
    // CHECK: start 0 1
    q.push_back(1);
    #1 $display("push %0d %0d", d, calls);
    // CHECK-NEXT: push 1 2
    reader.start(r);
    q.push_back(2);
    #1 $display("replace %0d %0d", d, calls);
    // CHECK-NEXT: replace 0 3
    r = '{3, 4};
    #1 $display("new %0d %0d", d, calls);
    // CHECK-NEXT: new 2 4
  end
endmodule
