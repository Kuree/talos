// RUN: %split-file %s %t
// RUN: talos --top=top -O0 --execution-tier=native %t/a.sv %t/b.sv -o %t/native
// RUN: not %t/native 2>&1 | FileCheck %s --implicit-check-not='$class'
// RUN: talos --top=top -O0 --execution-tier=bytecode %t/a.sv %t/b.sv -o %t/bytecode
// RUN: not %t/bytecode 2>&1 | FileCheck %s --implicit-check-not='$class'

// Each unit declares its own class Item. The compiler keeps them apart with a
// private path discriminator, which no rendering of a scope name shows.

// CHECK-DAG: A Item::hi
// CHECK-DAG: A sformatf Item::hi
// CHECK-DAG: INFO: {{.*}}a.sv:4: Item::hi: simulation time 0: A info
// CHECK-DAG: ERROR: {{.*}}a.sv:5: Item::hi: simulation time 0: immediate assertion failed.
// CHECK-DAG: B Item::hi

//--- a.sv
class Item;
  function void hi();
    $display("A %m");
    $info("A info");
    assert (0);
    $display("A sformatf %s", $sformatf("%m"));
  endfunction
endclass
module top;
  other o();
  initial begin
    static Item i = new;
    i.hi();
  end
endmodule

//--- b.sv
class Item;
  function void hi();
    $display("B %m");
  endfunction
endclass
module other;
  initial begin
    static Item i = new;
    #1 i.hi();
  end
endmodule
