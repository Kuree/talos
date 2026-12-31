// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// The method writes the property through another handle. The immediate
// assertion reads it through an array element (9.4.2.2, 8.4).
interface bus;
  int x;
endinterface
class C;
  int k;
  function void pick();
    k = 1;
  endfunction
endclass
module top;
  bus a(), b();
  virtual bus vs[2];
  C h[2], q;
  int i;
  initial #0 forever @* begin
    q.pick();
    assert (vs[h[i].k].x == 9) $display("selected 9");
    else $display("wrong selection");
  end
  initial begin
    h[0] = new;
    h[1] = new;
    q = h[0];
    vs[0] = a;
    vs[1] = b;
    #1 b.x = 9;
    #1 $display("done");
    $finish;
  end
endmodule
// CHECK: selected 9
// CHECK-NEXT: done
