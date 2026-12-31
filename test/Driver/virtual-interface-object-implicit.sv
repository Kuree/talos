// RUN: talos -O3 %s -o %t 2>&1 | FileCheck %s --check-prefix=WARN
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// Explicit waits react to the selected object behind a virtual interface,
// while @* reacts only to changes of the named virtual interface handle itself
// and warns once for the omitted property read (9.4.2.2, 25.9).
// WARN: warning: @* does not react to changes of 'v.obj
interface Bus;
  class Cell;
    int x;
  endclass
  Cell obj = new;
endinterface
module top;
  Bus a(), b();
  virtual Bus v;
  int star_res, explicit_res;
  initial begin
    v = a;
    a.obj.x = 10;
    b.obj.x = 20;
    #1;
    @* star_res = v.obj.x;
  end
  initial begin
    #1;
    @(v.obj.x) explicit_res = v.obj.x;
  end
  initial begin
    #2 b.obj.x = 21;
    #1 b.obj = new;
    #1 b.obj.x = 22;
    #1 a.obj.x = 11;
    #1 $display("before %0d %0d", star_res, explicit_res);
    // CHECK: before 0 11
    #1 v = b;
    #1 $display("after %0d %0d", star_res, explicit_res);
    // CHECK-NEXT: after 22 11
  end
endmodule
