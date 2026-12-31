// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// An NBA can retrigger the rearmed block for a named variable (9.4.2.2).
class C; int x; endclass
module top;
  C p=new;
  int d,q;
  initial #0 forever @* begin
    $display("property %0d=%0d",$time,p.x+d);
    if (p.x<5) p.x<=p.x+1;
  end
  initial #0 forever @* begin
    $display("variable %0d=%0d",$time,q);
    if (q<6) q<=q+1;
  end
  initial begin
    #1 d=1;
    #1 q=1;
    #1 $display("done");
    $finish(0);
  end
endmodule
// CHECK: property 1=1
// CHECK-NEXT: variable 2=1
// CHECK-NEXT: variable 2=2
// CHECK-NEXT: variable 2=3
// CHECK-NEXT: variable 2=4
// CHECK-NEXT: variable 2=5
// CHECK-NEXT: variable 2=6
// CHECK-NEXT: done
