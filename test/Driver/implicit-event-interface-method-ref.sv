// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// The wait follows the ref argument when it changes and the member of
// the interface it currently names (9.4.2.2, 13.5.2, 25.9).
interface bus;
  int x;
endinterface
class Reader;
  task watch(ref virtual bus v);
    forever @* begin
      if (v != null) $display("value %0d", v.x);
      else $display("null");
    end
  endtask
endclass
module top;
  bus a(), b();
  virtual bus v;
  Reader r = new;
  initial #0 r.watch(v);
  initial begin
    #1 v = a;
    #1 a.x = 2;
    #1 v = b;
    #1 a.x = 4;
    #1 b.x = 5;
    #1 v = null;
    #1 b.x = 7;
    #1 $display("done");
    $finish;
  end
endmodule
// CHECK: value 0
// CHECK-NEXT: value 2
// CHECK-NEXT: value 0
// CHECK-NEXT: value 5
// CHECK-NEXT: null
// CHECK-NEXT: done
