// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s

// A class method, static or virtual, a constructor and a randomize callback
// drive a net through a clocking output (IEEE 1800-2023 14.16).
module top;
  bit clk;
  wire [7:0] n;
  wire [3:0] hi, lo;
  always #5 clk = !clk;
  clocking cb @(posedge clk);
    output n;
    output pair = {hi, lo};
  endclocking

  class Base;
    function new(int x = 0);
      if (x != 0) cb.n <= x;
    endfunction
    virtual task drive(int x);
      cb.n <= x;
      cb.n <= x + 1;
      cb.pair <= x;
    endtask
    static function void put(int x);
      cb.n <= x;
    endfunction
  endclass

  class Derived extends Base;
    rand bit [7:0] r;
    constraint fixed { r == 8'h3c; }
    function new();
      super.new(8'h77);
    endfunction
    virtual task drive(int x);
      fork
        cb.pair <= x;
      join
    endtask
    function void post_randomize();
      cb.n <= r;
    endfunction
  endclass

  task show(string name);
    @(cb) #1 $display("%s %h %h%h", name, n, hi, lo);
  endtask

  initial begin
    automatic Base b = new;
    automatic Derived d;
    b.drive(8'h12);
    show("virtual");
    Base::put(8'h34);
    show("static");
    d = new;
    show("constructor");
    b = d;
    b.drive(8'h56);
    show("override");
    void'(d.randomize());
    show("callback");
    $finish;
  end
endmodule

// CHECK: virtual 13 12
// CHECK-NEXT: static 34 12
// CHECK-NEXT: constructor 77 12
// CHECK-NEXT: override 77 56
// CHECK-NEXT: callback 3c 56
