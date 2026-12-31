// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.vpi && %t.vpi | FileCheck %s

// The two destinations cross word boundaries. The first assign remains
// active on a after a whole-variable assign takes over b (10.6.1, 10.6.2).
module drivers(ref logic [70:0] a, ref logic [65:0] b);
  function automatic logic [136:0] stamp();
    return {7'b1xz0x01, $time, 2'bxz, $time};
  endfunction
  initial begin
    assign {a,b} = stamp();
    #1 assign b = {2'bzx, 64'd17};
  end
endmodule
module top;
  logic [70:0] x;
  logic [65:0] y;
  drivers u(x,y);
  initial begin
    #2 force {x,y} = '1;
    #3 release {x,y};
    #1 $display("%b %0d %b %0d", x[70:64], x[63:0], y[65:64], y[63:0]);
  end
endmodule

// CHECK: 1xz0x01 5 zx 17
