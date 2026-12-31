// RUN: talos -O3 %s -o %t
// RUN: not --status=19 %t 2>&1 | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t
// RUN: not --status=19 %t 2>&1 | FileCheck %s

// A disabled constraint and a false guard suppress the read. A live read
// through a null interface is fatal (18.5.12, 18.9, 25.9).
interface Bus;
  class Cell;
    int x;
  endclass
  Cell obj = new;
endinterface
module top;
  Bus a(), b();
  class C;
    virtual Bus h;
    bit active;
    rand int y;
    constraint c { if (active) y == h.obj.x; else y == 2; }
  endclass
  C p = new;
  initial begin
    if (!p.randomize() || p.y != 2) $fatal(1, "guard failed");
    p.active = 1;
    p.c.constraint_mode(0);
    if (!p.randomize()) $fatal(1, "disabled block failed");
    p.c.constraint_mode(1);
    void'(p.randomize());
    // CHECK: virtual interface member access used a null or invalid handle.
  end
endmodule
