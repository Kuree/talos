// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

interface Bus;
  class Count; static byte x; endclass
  Count obj = new;
endinterface
module top;
  Bus a(), b();
  class Request;
    virtual Bus h;
    rand byte y;
    constraint value { y == h.obj.x; }
  endclass
  Request r = new;
  int ok;
  initial begin
    a.obj.x = 8; b.obj.x = 14;
    r.h = b;
    ok = r.randomize();
    $display("%0d %0d", ok, r.y);
    r.h = a;
    ok = r.randomize();
    $display("%0d %0d", ok, r.y);
  end
endmodule

// CHECK: 1 14
// CHECK-NEXT: 1 8
