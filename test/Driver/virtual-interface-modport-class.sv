// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// A modport name can hide an unrelated item (25.5.4). Resolve the
// receiver in the selected instance and evaluate each index once (25.9).
interface Bus;
  class Reader;
    string id;
    function string get(); return id; endfunction
  endclass
  Reader r[2], alias_r = new;
  int idx;
  initial r[1] = new;
  modport mp(input r, .alias_r(r[idx]));
endinterface

module top;
  Bus a(), b(), c();
  virtual Bus.mp v[2];
  int i, j;
  function automatic int index_v(); i++; return 1; endfunction
  function automatic int index_r(); j++; return 1; endfunction
  initial begin
    #1 a.r[1].id = "A";
    b.r[1].id = "B";
    c.r[1].id = "C";
    v[1] = b;
    $display("%s", v[index_v()].r[index_r()].get());
    c.idx = 1;
    v[1] = c;
    $display("%s", v[index_v()].alias_r.get());
    $display("%0d %0d", i, j);
  end
  // CHECK: B
  // CHECK-NEXT: C
  // CHECK-NEXT: 2 1
endmodule
