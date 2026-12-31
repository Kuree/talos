// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t && %t | FileCheck %s

interface Bus;
  class C;
    string name;
    function string get(); return name; endfunction
  endclass
  C obj[2];
  initial obj[1] = new;
endinterface

module top;
  Bus a(), b(), c();
  virtual Bus v[3];
  int calls, subscripts;
  function automatic int choose(); calls++; return 2; endfunction
  function automatic int index_of(); subscripts++; return 1; endfunction
  initial begin
    v[0] = a;
    v[1] = b;
    v[2] = c;
    #1 c.obj[1].name = "last";
    $write("%s ", v[choose()].obj[index_of()].get());
    // CHECK: last 1 1
    #1 $display("%0d %0d", calls, subscripts);
  end
endmodule
