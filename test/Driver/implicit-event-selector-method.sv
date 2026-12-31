// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// The method cannot run on a write to the selected interface signal.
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
// CHECK-NOT: {{.}}
// CHECK: done
