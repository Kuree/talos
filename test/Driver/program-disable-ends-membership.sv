// RUN: talos -O1 %s -o %t && %t | FileCheck %s

// IEEE 1800-2023 9.6.2: disabling a named block also terminates the activity
// enabled within it, here a thread forked in the block. That thread then no
// longer keeps its program running, so the simulation ends once the program's
// initial procedure has ended (24.3).
// CHECK: 3 disabled
// CHECK-NEXT: 3 final
// CHECK-NOT: {{.}}

module top;
  program p;
    initial begin : blk
      fork
        #4 $display("%0t child", $time);
      join_none
      #100;
    end
  endprogram
  initial begin
    #3 disable p.blk;
    $display("%0t disabled", $time);
  end
  // Bounds the run if the program never ends.
  initial #12 $finish;
  final $display("%0t final", $time);
endmodule
