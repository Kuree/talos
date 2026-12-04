// RUN: rm -rf %t && mkdir -p %t && cd %t
// RUN: talos --top=dump_vcd_vpi_delay_cells --vpi=full %s -o %t/cells.sim
// RUN: %t/cells.sim > /dev/null
// RUN: FileCheck %s < %t/cells.vcd

// IEEE 1800-2023 21.7.1.2: $dumpvars dumps the variables of the scope. Under
// --vpi=full the gate keeps its rise, fall and turn-off delays in delay cells
// that vpi_put_delays writes (38.32). The cells are no variables of the
// module, so the dump lists only `a` and `y`.
// CHECK: $scope module dump_vcd_vpi_delay_cells $end
// CHECK-NEXT: $var reg 1 {{.+}} a $end
// CHECK-NEXT: $var wire 1 {{.+}} y $end
// CHECK-NEXT: $upscope $end

`timescale 1ns / 1ns
module dump_vcd_vpi_delay_cells;
  reg a = 0;
  wire y;
  buf #(2, 3) g(y, a);
  initial begin
    $dumpfile("cells.vcd");
    $dumpvars(0, dump_vcd_vpi_delay_cells);
    #5 a = 1;
    #10 $finish;
  end
endmodule
