// RUN: talos -O0 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 16.4. Select the actual once. A ref still reads the
// selected variable when called. Neither looking for a net for %v nor
// outlining the Postponed display of $strobe should repeat an input.
module top;
  int i, j, k, calls, a[2], q[2][$];
  logic [1:0] bits = 3;
  function automatic void show(const ref int x);
    $display("live %0d", x);
  endfunction
  function automatic int count();
    return ++calls;
  endfunction

  initial begin
    assert #0 (1) show(a[i++]);
    a[0] = 17;
    $display("index %0d", i);
    #1;
    assert #0 (1) q[j++].push_back(13);
    assert #0 (1) $display("bit %v", bits[k++]);
    bits = 0;
    $display("indices %0d %0d", j, k);
    #1;
    assert #0 (1) $strobe("strobe %0d", count());
    $display("calls %0d", calls);
    #1 $display("after %0d %0d %0d %0d %0d", i, j, k, calls, q[0][0]);
  end
endmodule

// CHECK: index 1
// CHECK-NEXT: live 17
// CHECK-NEXT: indices 1 1
// CHECK-NEXT: bit St1
// CHECK-NEXT: calls 1
// CHECK-NEXT: strobe 1
// CHECK-NEXT: after 1 1 1 1 13
