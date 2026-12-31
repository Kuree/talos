// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// Only the last assign still drives d and is evaluated on release
// (10.6.1, 10.6.2).
module top;
  int k = 3, d, q[$], calls;
  function automatic int read(int x);
    calls++;
    return q.size() + x;
  endfunction

  initial begin
    assign d = read(k);
    #1 $display("first %0d %0d", d, calls);
    // CHECK: first 3 1
    fork
      begin
        repeat (2) begin
          assign d = read(5);
          #1 $display("again %0d %0d", d, calls);
          // CHECK-NEXT: again 5 2
          // CHECK-NEXT: again 5 3
        end
      end
      #1 k = 7;
    join
    q.push_back(1);
    #1 $display("push %0d %0d", d, calls);
    // CHECK-NEXT: push 6 4
    force d = 99;
    #1 release d;
    #0 $display("release %0d %0d", d, calls);
    // CHECK-NEXT: release 6 5
    deassign d;
    q.push_back(2);
    #1 $display("retired %0d %0d", d, calls);
    // CHECK-NEXT: retired 6 5
  end
endmodule
