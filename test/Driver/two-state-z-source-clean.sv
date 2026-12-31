// RUN: talos -O3 --two-state %s -o %t 2>&1 | FileCheck %s --check-prefix=NOWARN --allow-empty
// RUN: %t | FileCheck %s --check-prefix=VAL
// RUN: talos -O3 --two-state --execution-tier=bytecode %s -o %t.bc 2>&1 | FileCheck %s --check-prefix=NOWARN --allow-empty
// RUN: %t.bc | FileCheck %s --check-prefix=VAL
// RUN: talos -O3 %s -o %t.4s 2>&1 | FileCheck %s --check-prefix=NOWARN --allow-empty
// RUN: %t.4s | FileCheck %s --check-prefix=VAL

// NOWARN-NOT: warning:

// A design with no z source emits zero warnings for pulled nets driven by
// array query calls, permanently enabled gates, user functions, casez/?,
// ==?/?, inside/?, and 2-state $value$plusargs.
module top;
  logic [3:0] d = 4'd1;
  bit en = 0;
  int count = 0;
  wire x;
  bufif1 (x, en, 1'b1);
  tri1 a = x;
  tri1 [3:0] b, c, f_out;
  function automatic logic [3:0] f(logic [3:0] v);
    logic [3:0] r;
    casez (v)
      4'b0??1: r = (v ==? 4'b000?) ? 4'd1 : 4'd7;
      default: r = (v inside {4'b0??0}) ? 4'd2 : 4'd0;
    endcase
    return r;
  endfunction
  assign b = $left(d);
  assign c = $unsigned(d);
  assign f_out = f(d);
  initial begin
    void'($value$plusargs("count=%d", count));
    #1 $display("%b %h%h%h", a, b, c, f_out);
    // VAL: 0 311
    d = 4'd7;
    en = 1;
    #1 $display("%b %h%h%h", a, b, c, f_out);
    // VAL: 1 377
    $finish;
  end
endmodule
