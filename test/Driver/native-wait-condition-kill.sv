// RUN: talos %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 9.7: a wait expression or an iff guard may call a function
// that kills a process. The runtime evaluates the expression for the waiting
// process; a kill of another process completes there, and the waiter goes on
// as its expression says.

// CHECK: wait killed: 4
// CHECK-NEXT: iff killed: 4
// CHECK-NEXT: PASS
module top;
  process first, second;
  logic clk = 0, go = 0;
  function automatic bit die(process target);
    target.kill();
    return 1;
  endfunction
  initial begin
    first = process::self();
    #10 $display("first after kill");
  end
  initial begin
    second = process::self();
    #10 $display("second after kill");
  end
  initial begin
    wait (go && die(first));
    $display("wait killed: %0d", first.status());
    @(posedge clk iff die(second));
    $display("iff killed: %0d", second.status());
    $display("PASS");
  end
  initial begin
    #1 go = 1;
    #1 clk = 1;
  end
endmodule
