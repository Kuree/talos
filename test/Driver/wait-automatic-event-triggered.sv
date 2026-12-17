// RUN: talos -O0 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 15.5.3: a wait on the triggered state of an automatic event
// wakes when the event is triggered, as one on a static event does.

module top;
  initial begin
    fork
      begin
        automatic event ae;
        fork begin #2 ->ae; end join_none
        wait (ae.triggered) $display("%0t triggered", $time);
      end
      begin
        automatic event late;
        fork begin #1 ->late; end join_none
        #1 wait (late.triggered) $display("%0t same step", $time);
      end
    join_none
    #3 $display("%0t end", $time);
    $finish;
  end
endmodule

// CHECK-NOT: {{^0 }}
// CHECK-DAG: 1 same step
// CHECK-DAG: 2 triggered
// CHECK: 3 end
