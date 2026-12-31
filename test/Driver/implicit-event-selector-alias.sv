// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// Aliases of a selector add no properties or interface signals.
interface bus;
  int k, x;
endinterface
class C;
  int k, x;
endclass
module top;
  bus a(), b(), c();
  virtual bus v, w, vs[2];
  C h[2], p, q;
  int i, j;
  function automatic void set_index();
    a.k = 1;
  endfunction
  task automatic set_one(ref int r);
    r = 1;
  endtask
  task automatic watch(ref int r);
    forever @* begin
      i = 1;
      $display("ref %0d", vs[r].x);
    end
  endtask
  task automatic update(ref int r);
    forever @* begin
      r = 1;
      $display("update %0d", h[j].x);
    end
  endtask
  initial #0 watch(i);
  initial #0 update(j);
  initial #0 forever @* begin
    automatic virtual bus copy = w;
    copy.k = 1;
    $display("copy %0d", h[v.k].x);
  end
  initial #0 forever @* begin
    set_index();
    $display("static %0d", vs[vs[0].k].x);
  end
  initial #0 forever @* begin
    set_one(q.k);
    $display("property %0d", vs[p.k].x);
  end
  initial begin
    v = c;
    w = c;
    vs[0] = a;
    vs[1] = b;
    h[0] = new;
    h[1] = new;
    p = new;
    q = p;
    #1 b.x = 7;
    #1 h[1].x = 8;
    #1 $display("done");
    $finish;
  end
endmodule
// CHECK-NOT: {{.}}
// CHECK: done
