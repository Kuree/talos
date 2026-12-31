// RUN: talos -O3 -emit-sim %s -o - | FileCheck %s --check-prefix=SIM
// RUN: talos -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.2s
// RUN: %t.2s | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.vpi
// RUN: %t.vpi | FileCheck %s

`timescale 1ns/1ns

// IEEE 1800-2023 4.4.2.9, 13.4.2: ordinary static functions with `case` output
// assignments that no postponed call reaches do not allocate design storage or
// retain per-call termination checks.
module top;
  int v, s;
  bit sel;
  function void f0(output int y); case (sel) 1: y = 1; default: y = 4; endcase endfunction
  function void f1(output int y); case (sel) 1: y = 2; default: y = 3; endcase endfunction
  function void f2(output int y); case (sel) 1: y = 3; default: y = 2; endcase endfunction
  function void f3(output int y); case (sel) 1: y = 4; default: y = 1; endcase endfunction

  initial begin
    repeat (4) begin
      #1 sel = !sel;
      f0(v); s += v;
      f1(v); s += v;
      f2(v); s += v;
      f3(v); s += v;
    end
    $display("sum %0d", s);
  end
endmodule

// SIM-COUNT-1: simulation.termination.requested
// SIM-NOT: simulation.termination.requested
// CHECK: sum 40
