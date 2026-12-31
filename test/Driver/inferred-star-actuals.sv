// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// @* reads actual arguments even for copy-out. Only indices and conditions
// of a pure assignment target are inputs (9.4.2.2).
interface I; int x,y; endinterface
class C; int x; endclass
module top;
  I left(),right();
  virtual I v=left;
  C a=new, b=new, p=a;
  int d=3, last;
  bit k;
  event e;
  task automatic bump(inout int x); x+=7; endtask
  task automatic put(output int y); y=6; endtask
  initial #0 @* bump(v.x);
  initial #0 @* put(v.y);
  initial #0 forever @* begin (k ? p : b).x=d; if(0) wait(e.triggered); last=$time; end
  initial begin
    right.x=5;
    #1 v=right; p=b;
    #1 ->e;
    #1 $display("%0d %0d %0d %0d",right.x,right.y,b.x,last);
    d=4;
    #1 $display("%0d %0d",b.x,last);
    $finish(0);
  end
endmodule
// CHECK: 12 6 0 0
// CHECK-NEXT: 4 3
