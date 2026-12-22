// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --vpi=full --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A class may have an embedded covergroup under --vpi=full, also with type
// options, and an array may have covergroups as elements (IEEE 1800-2023 19.3,
// 19.4, 19.7).
module top;
  class A;
    bit [1:0] m;
    covergroup cg;
      type_option.weight = 2;
      type_option.comment = $sformatf("%0d", 4);
      coverpoint m { type_option.goal = 90; }
    endgroup
    function new();
      cg = new;
    endfunction
  endclass
  class B extends A;
    bit n;
    covergroup extends cg;
      coverpoint n;
    endgroup
    function new();
      super.new();
      cg = new;
    endfunction
  endclass
  bit o;
  covergroup plain;
    coverpoint o;
  endgroup
  plain list[2];
  A a = new;
  B b = new;
  initial begin
    a.cg.sample();
    b.cg.sample();
    // CHECK: 25.00 37.50 2 4
    $display("%.2f %.2f %0d %s", a.cg.get_inst_coverage(),
             b.cg.get_inst_coverage(), a.cg.type_option.weight,
             a.cg.type_option.comment);
    list[1] = new;
    list[1].sample();
    // CHECK-NEXT: 50.00
    $display("%.2f", list[1].get_inst_coverage());
  end
endmodule
