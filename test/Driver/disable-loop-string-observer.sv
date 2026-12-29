// RUN: talos -O3 -emit-sim %s -o - | FileCheck %s --check-prefix=SIM
// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// IEEE 1800-2023 9.4.2, 9.6.2, 6.21: waiting on a string expression does not
// allocate a one-element dynamic-array box per wait, and disabling a waiting
// loop releases automatic states allocated inside the disabled block.
module top;
  string s = "hi";
  event e;
  bit v[2];
  int exits = 0;
  initial begin
    repeat (10) begin
      begin : b_str
        forever @(s or e);
      end
      begin : b_expr
        forever @({s, "."});
      end
      begin : b_auto
        forever begin
          automatic integer j = exits % 2;
          @(posedge v[j]);
        end
      end
      exits++;
      #1;
    end
    @(s or e);
    $display("done %0d %s", exits, s);
  end
  initial begin
    #1;
    repeat (10) begin
      disable b_str;
      #1 disable b_expr;
      #1 disable b_auto;
      #2;
    end
    #1 s = "ok";
  end
endmodule

// SIM-NOT: simulation.container.create
// CHECK: done 10 ok
