// A wait condition that reads functional coverage is evaluated again when a
// sample changes the coverage (IEEE 1800-2023 9.4.3, 19.8, 19.9): of an
// instance, a type, an embedded covergroup, the design, or within a function.
// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s

class C;
  int v;
  covergroup cg;
    coverpoint v { bins b[] = {[0:3]}; }
  endgroup
  function new;
    cg = new;
  endfunction
endclass

module top;
  int v;
  covergroup group;
    coverpoint v { bins b[] = {[0:3]}; }
  endgroup
  group g = new;
  C c = new;

  function automatic bit reached(real goal);
    return g.get_inst_coverage() >= goal;
  endfunction

  initial begin
    wait (g.get_inst_coverage() >= 50.0);
    $display("instance %0t", $time);
  end
  initial begin
    wait (group::get_coverage() >= 75.0);
    $display("type %0t", $time);
  end
  initial begin
    wait (reached(100.0));
    $display("function %0t", $time);
  end
  initial begin
    wait (c.cg.get_inst_coverage() >= 25.0);
    $display("embedded %0t", $time);
  end
  initial begin
    wait ($get_coverage() >= 100.0);
    $display("design %0t", $time);
  end

  initial begin
    for (int i = 0; i < 4; i++) begin
      #1 v = i;
      g.sample();
    end
    for (int i = 0; i < 4; i++) begin
      #1 c.v = i;
      c.cg.sample();
    end
    #1 $display("end");
    $finish(0);
  end
endmodule

// CHECK: instance 2
// CHECK-NEXT: type 3
// CHECK-NEXT: function 4
// CHECK-NEXT: embedded 5
// CHECK-NEXT: design 8
// CHECK-NEXT: end
