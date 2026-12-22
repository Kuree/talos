// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s
// RUN: talos --execution-tier=native -O0 %s -o %t/native0
// RUN: %t/native0 | FileCheck %s

// A method called through an interface class (IEEE 1800-2023 8.26) reaches the
// nets and events that it uses, also where the class inherits the method or
// the interface class extends others.
module top;
  logic [7:0] d = 5;
  wire [7:0] n = d;
  wire [7:0] m;
  event ev;
  bit clk;
  int seen;
  clocking cb @(posedge clk);
    output m;
  endclocking

  interface class Get;
    pure virtual function int get(int x);
    pure virtual task go(int x);
  endclass
  interface class Other;
    pure virtual function int other();
  endclass
  interface class Both extends Get, Other;
    pure virtual function void last();
  endclass

  class Base;
    virtual function int get(int x);
      return n + x;
    endfunction
    virtual task go(int x);
      @ev;
      seen = n * x;
    endtask
  endclass
  class Inherits extends Base implements Get;
  endclass
  class Overrides extends Inherits implements Both;
    virtual function int get(int x);
      return n[3:0] + 1 + x;
    endfunction
    virtual function int other();
      return n[7:4];
    endfunction
    virtual function void last();
      ->ev;
    endfunction
  endclass
  class Drives implements Both;
    virtual function int get(int x);
      return x;
    endfunction
    virtual task go(int x);
      cb.m <= x;
    endtask
    virtual function int other();
      return m;
    endfunction
    virtual function void last();
    endfunction
  endclass

  initial begin
    automatic Inherits a = new;
    automatic Overrides b = new;
    automatic Drives c = new;
    automatic Get get;
    automatic Other other;
    automatic Both both;
    #1;
    // CHECK: 8
    get = a;
    $display("%0d", get.get(3));
    // CHECK-NEXT: 9
    get = b;
    $display("%0d", get.get(3));
    // CHECK-NEXT: 3
    get = c;
    $display("%0d", get.get(3));
    d = 8'h27;
    #1;
    // CHECK-NEXT: 2 2 9
    both = b;
    other = b;
    $display("%0d %0d %0d", both.other(), other.other(), both.get(1));
    fork
      both.go(2);
      #1 both.last();
    join
    // CHECK-NEXT: 78
    $display("%0d", seen);
    both = c;
    other = c;
    both.go(66);
    #1 clk = 1;
    // CHECK-NEXT: 66 66
    #1 $display("%0d %0d", both.other(), other.other());
    $finish(0);
  end
endmodule
