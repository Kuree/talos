// RUN: talos -emit-sim %s -o %t 2>&1 | FileCheck %s --implicit-check-not='warning:'

// Each block with an inferred list gets at most one warning, also when it is
// in a fork or all its handles are local (IEEE 1800-2023 9.4.2.2). The name is
// as in the source (25.5.4).
interface I;
  int a, d;
  modport M(input .p({a, d}));
endinterface
class C; int x; endclass
module top;
  I u();
  virtual I.M list[2];
  C p=new, b=new;
  bit i;
  longint z;
  function automatic int f(); return 0; endfunction
  initial fork
    forever @* $display("%0d",p.x);
  join_none
  initial fork
    fork
      @* $display("%0d",b.x);
    join
  join_none
  task automatic observe();
    mailbox #(int) m=new;
    @* $display("%0d",m.num());
  endtask
  initial observe();
  always @* z=(i ? b : p).x;
  always_comb $display("%0d",list[f()].p);
endmodule

// CHECK-DAG: :19:31): warning: @* does not react to changes of 'p.x'
// CHECK-DAG: :23:25): warning: @* does not react to changes of 'b.x'
// CHECK-DAG: :28:23): warning: @* does not react to changes of 'm.num()'
// CHECK-DAG: :31:16): warning: @* does not react to changes of '(i ? b : p).x'
// CHECK-DAG: :32:30): warning: always_comb does not react to changes of 'list[f()].p'
