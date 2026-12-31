// RUN: talos -O3 %s -o %t && %t 2>&1 | FileCheck %s --implicit-check-not=violation
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc 2>&1 | FileCheck %s --implicit-check-not=violation

// A wait reads the receiver of v.x. It cannot execute the store, the
// qualified case or the call behind the null check (9.4.2.2).
interface bus;
  int x, k;
endinterface
class C;
  int k;
endclass
module top;
  bus a(), b();
  virtual bus v;
  C p, table_of_objects[2];
  int z, d, calls;
  function automatic int index_of(C obj);
    calls++;
    return obj.k;
  endfunction
  initial #0 forever @* begin
    automatic virtual bus t = v;
    t.k = 7;
    unique case (d)
      1: z = v.x;
    endcase
    if (p != null) z += table_of_objects[index_of(p)].k;
    $display("at %0d value %0d", $time, z);
  end
  initial begin
    v = a;
    table_of_objects[0] = new;
    table_of_objects[1] = new;
    #1 $display("initial %0d", a.k);
    #1 d = 1;
    #1 b.x = 9;
    #1 p = new;
    #1 a.x = 5;
    #1 $display("final %0d calls %0d", a.k, calls);
    $finish;
  end
endmodule
// CHECK: initial 0
// CHECK-NEXT: at 2 value 0
// CHECK-NEXT: at 4 value 0
// CHECK-NEXT: at 5 value 5
// CHECK-NEXT: final 7 calls 2
