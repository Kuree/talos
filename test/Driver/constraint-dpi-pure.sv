// RUN: %target_clang %target_pic -c %S/Inputs/dpi_impl.c -I%resource_dir/include -o %t.o
// RUN: talos -O3 %s %t.o -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s %t.o -o %t
// RUN: %t | FileCheck %s

// Pure DPI calls keep the argument priority of the wrapper (18.5.11, 35.5.2).
module top;
  import "DPI-C" pure function int dpi_add(input int value);
  class C;
    rand int x, y;
    function int add(int value);
      return dpi_add(value);
    endfunction
    constraint c { x inside {[1:3]}; y == add(x); }
  endclass
  C c = new;
  bit [3:0] seen;
  int bad;
  initial begin
    repeat (64) begin
      if (!c.randomize() || c.y != c.x + 5) bad++;
      seen[c.x] = 1;
    end
    $display("bad=%0d seen=%b", bad, seen);
    // CHECK: bad=0 seen=1110
  end
endmodule
