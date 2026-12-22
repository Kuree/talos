// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O0 %s -o %t/o0
// RUN: %t/o0 | FileCheck %s
// RUN: talos --execution-tier=native -O3 %s -o %t/o3
// RUN: %t/o3 | FileCheck %s

// A constraint may call a static method through a handle, and the method gets
// no object, so that the handle may be null (IEEE 1800-2023 8.10, 18.5.11).
module top;
  class Helper;
    static int base = 1;
    static function int twice(int x);
      return base + x * 2;
    endfunction
    static function int sum(int count);
      int total = 0;
      for (int i = 1; i <= count; i++) total += i;
      return total;
    endfunction
  endclass
  class Packet;
    rand int y, z;
    rand bit [2:0] n;
    Helper helper;
    constraint c { y == helper.twice(4); n == 5; z == helper.sum(n); }
  endclass
  Packet p = new;
  initial begin
    // CHECK: 1 9 15
    $display("%0d %0d %0d", p.randomize(), p.y, p.z);
    p.helper = new;
    Helper::base = 3;
    // CHECK-NEXT: 1 11 15
    $display("%0d %0d %0d", p.randomize(), p.y, p.z);
  end
endmodule
