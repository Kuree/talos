// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// Disabling another process leaves this evaluation running (9.6.2).
class Box;
  int x;
endclass
module top;
  Box obj;
  int d, done;
  function automatic int read();
    int v = obj.x;
    disable worker;
    return v;
  endfunction

  initial begin
    obj = new;
    obj.x = 1;
    fork
      begin : worker
        #3 done = 1;
      end
    join_none
    #1 assign d = read();
    #1 obj.x = 2;
    #2 $display("%0d %0d", d, done);
    // CHECK: 2 0
  end
endmodule
