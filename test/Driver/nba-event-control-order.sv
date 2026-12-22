// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s

// Nonblocking assignments that wait for one event update a variable in the
// order the statements were executed (IEEE 1800-2023 4.6, 10.4.2).
module top;
  typedef union { logic [31:0] w; bit [7:0] b[4]; } u_t;
  class C;
    u_t u;
    bit [7:0] x;
  endclass
  C c = new;
  bit clk;
  u_t u;
  logic [31:0] m;

  task tick();
    #1 clk = 1;
    #1 clk = 0;
  endtask

  initial begin
    m = 'z;
    m <= @(posedge clk) 'x;
    m[7:0] <= @(posedge clk) '1;
    tick();
    $display("whole, part %h", m);
    m[7:0] <= @(posedge clk) '1;
    m <= @(posedge clk) 'x;
    tick();
    $display("part, whole %h", m);
    u.w <= @(posedge clk) 'x;
    u.b[0] <= @(posedge clk) '1;
    tick();
    $display("union %h", u.w);
    c.u.w <= @(posedge clk) 'x;
    c.u.b[0] <= @(posedge clk) '1;
    tick();
    $display("class union %h", c.u.w);
    c.x <= @(posedge clk) 1;
    c.x <= @(posedge clk) 2;
    c.x <= @(posedge clk) 3;
    tick();
    $display("property %h", c.x);
    c.x <= @(posedge clk) 4;
    #1 c.x <= @(posedge clk) 5;
    tick();
    $display("later %h", c.x);
    c.x <= repeat (2) @(posedge clk) 6;
    tick();
    c.x <= @(posedge clk) 7;
    tick();
    $display("repeat %h", c.x);
  end
endmodule

// CHECK: whole, part xxxxxxff
// CHECK-NEXT: part, whole xxxxxxxx
// CHECK-NEXT: union xxxxxxff
// CHECK-NEXT: class union xxxxxxff
// CHECK-NEXT: property 03
// CHECK-NEXT: later 05
// CHECK-NEXT: repeat 07
