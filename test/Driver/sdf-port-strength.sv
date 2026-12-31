// RUN: %split-file %s %t
// RUN: cd %t && talos design.sv -o sim && ./sim | FileCheck %s
// RUN: cd %t && ./sim +apply | FileCheck %s
// RUN: cd %t && talos -DABSENT design.sv -o sim && ./sim | FileCheck %s
// RUN: cd %t && talos --two-state design.sv -o sim && ./sim | FileCheck %s

// CHECK: 29 We1 We1 0
// CHECK-NEXT: 69 We1 We1 0

//--- design.sv
`timescale 1ns/1ns
module load(input wire i, output wire y);
  nmos (y, i, 1'b1);
  pulldown (y);
endmodule
module top;
  bit a;
  wire w, y;
  assign (weak1, weak0) w = a;
  load u(w, y);
`ifdef ABSENT
  initial $sdf_annotate("absent.sdf");
`else
  initial if ($test$plusargs("apply")) #34 $sdf_annotate("delay.sdf");
`endif
  initial repeat (2) begin
    #20 a = 1;
    #9 $display("%0d %v %v %b", $time, w, u.i, y);
    #11 a = 0;
  end
endmodule

//--- delay.sdf
(DELAYFILE (SDFVERSION "4.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "load") (INSTANCE u)
    (DELAY (ABSOLUTE (PORT i (5))))))

//--- absent.sdf
(DELAYFILE (SDFVERSION "4.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "load") (INSTANCE u)
    (DELAY (ABSOLUTE (PORT i ()) (PORT i (1::3))))))
