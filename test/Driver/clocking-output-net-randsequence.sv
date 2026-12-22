// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s

// A production of a randsequence statement is the only driver of a net through
// a clocking output (IEEE 1800-2023 14.16, 18.17).
interface bus(input bit clk);
  wire [7:0] n;
  clocking cb @(posedge clk);
    output n;
  endclocking
endinterface

module top;
  bit clk;
  wire [7:0] direct, nested, called, method;
  always #5 clk = !clk;
  bus i0(clk);
  virtual bus vi = i0;
  clocking cb @(posedge clk);
    output direct, nested, called, method;
  endclocking

  task drive(int x);
    randsequence(main)
      main : put(x);
      put(int v) : { cb.called <= v; };
    endsequence
  endtask

  class C;
    task drive(int x);
      randsequence(main)
        main : { cb.method <= x; };
      endsequence
    endtask
  endclass

  initial begin
    automatic C c = new;
    randsequence(main)
      main : first second;
      first : { cb.direct <= 8'h11; };
      second : {
        randsequence(inner)
          inner : { cb.nested <= 8'h22; };
        endsequence
        vi.cb.n <= 8'h55;
      };
    endsequence
    drive(8'h33);
    c.drive(8'h44);
    @(cb) #1 $display("%h %h %h %h %h", direct, nested, called, method, i0.n);
    $finish;
  end
endmodule

// CHECK: 11 22 33 44 55
