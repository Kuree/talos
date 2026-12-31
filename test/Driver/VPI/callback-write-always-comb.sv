// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib %S/Inputs/callback-write-always-comb.c -I%resource_dir/include -o %t.so
// RUN: talos --vpi=full -O3 %s %t.so -o %t.exe
// RUN: %t.exe | FileCheck %s
// RUN: talos --vpi=full --execution-tier=bytecode %s %t.so -o %t.bc.exe
// RUN: %t.bc.exe | FileCheck %s

// While a block runs, its write of an element of `a` starts a callback of the
// client, and that writes the same element of `b` (IEEE 1800-2023 38.36.1). The
// block does not write `b`. So always_comb and always_latch run again for it
// (9.2.2.2.1), also when each may write through a virtual interface what it
// reads. An event control does not wait while its body runs (9.4.2), so it does not
// see the change. The routine of a system task writes for the block
// that calls it (36.8.3): the last block does not wake itself.

interface I;
  int g;
endinterface

module top;
  I i();
  virtual I v = i;
  int a[4], b[4], x, y[4], z[3], count, sum;

  always_comb begin
    y[0] = b[0];
    z[0] = i.g;
    v.g = 1;
    a[0] = x;
  end
  always_latch begin
    y[1] = b[1];
    z[1] = i.g;
    v.g = 1;
    a[1] = x;
  end
  // The callback runs when the update of a[2] takes effect.
  always_comb begin
    y[2] = b[2];
    z[2] = i.g;
    v.g <= 1;
    a[2] <= x;
  end
  always @(b[3] or x) begin
    y[3] = b[3];
    a[3] = x;
  end
  always_comb begin
    sum = count + x;
    $add_one(count);
  end

  initial begin
    #1 x = 1;
    // CHECK: 11 11 11 11
    // CHECK-NEXT: 11 11 11 0
    #1 $display("%0d %0d %0d %0d", b[0], b[1], b[2], b[3]);
    $display("%0d %0d %0d %0d", y[0], y[1], y[2], y[3]);
    // CHECK-NEXT: 2 2
    $display("%0d %0d", count, sum);
    #1 x = 5;
    // CHECK-NEXT: 15 15 15 15
    // CHECK-NEXT: 15 15 15 11
    #1 $display("%0d %0d %0d %0d", b[0], b[1], b[2], b[3]);
    $display("%0d %0d %0d %0d", y[0], y[1], y[2], y[3]);
    // CHECK-NEXT: 3 7
    $display("%0d %0d", count, sum);
    $finish(0);
  end
endmodule
