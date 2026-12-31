// RUN: talos -O3 %s -o %t
// RUN: not --status=19 %t 2>&1 | FileCheck %s --check-prefix=CONST
// RUN: not --status=19 %t +COND 2>&1 | FileCheck %s --check-prefix=COND
// RUN: talos -O3 --execution-tier=bytecode %s -o %t
// RUN: not --status=19 %t 2>&1 | FileCheck %s --check-prefix=CONST
// RUN: not --status=19 %t +COND 2>&1 | FileCheck %s --check-prefix=COND

// The access checks the handle before evaluating any operand, even when
// both selected values are constants (11.3.5, 25.5.4, 25.9).
interface Bus;
  localparam bit [3:0] A = 10;
  localparam bit USE = 0;
  bit [3:0] a, b;
  modport rd(input .p({A, 4'hb}), .q({USE ? a : 4'h5, USE ? b : 4'hc}));
endinterface
module top;
  Bus i();
  virtual Bus.rd v[2];
  int idx, calls;
  bit [7:0] result;
  function automatic int pick(int k);
    calls++;
    return k;
  endfunction
  initial begin
    v[0] = i;
    for (idx = 0; idx < 2; idx++) begin
      #1;
      if ($test$plusargs("COND"))
        result = v[pick(idx)].q;
      else
        result = v[pick(idx)].p;
      $display("value %h calls %0d", result, calls);
    end
    $display("unexpected");
  end
endmodule

// CONST-DAG: value ab calls 1
// CONST-DAG: virtual interface member access used a null or invalid handle
// CONST-NOT: unexpected
// COND-DAG: value 5c calls 1
// COND-DAG: virtual interface member access used a null or invalid handle
// COND-NOT: unexpected
