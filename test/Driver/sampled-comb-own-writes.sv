// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O0 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 9.2.2.2.1: always_comb is not sensitive to what the block or
// a function that it calls writes, nor to what only the action of an immediate
// assertion reads. The samples and histories of these variables are no
// exception.
module top;
  bit c, d;
  bit whole, byRef, act, fnAct;
  bit [3:0] bits;
  int wholeRuns, bitRuns, refRuns, actRuns, fnRuns;

  function automatic void put(ref bit target, input bit value);
    target = value;
  endfunction
  function automatic bit get();
    return $sampled(d);
  endfunction
  function automatic bit store();
    assert (1) return $sampled(d);
    return 0;
  endfunction

  always_comb begin
    whole = !$past(whole, 1, , @(posedge c));
    wholeRuns++;
  end
  always_comb begin
    bits[1] = !$past(bits[1], 1, , @(posedge c));
    bitRuns++;
  end
  always_comb begin
    put(byRef, !$sampled(byRef));
    refRuns++;
  end
  always_comb begin
    actRuns++;
    assert (1) act = get();
  end
  always_comb begin
    fnRuns++;
    fnAct = store();
  end

  initial begin
    repeat (3) begin
      #1 c = 1; d = 1;
      #1 c = 0;
    end
    #1 $display("whole %b %0d", whole, wholeRuns);
    $display("bits %b %0d", bits, bitRuns);
    $display("ref %b %0d", byRef, refRuns);
    $display("action %b %0d", act, actRuns);
    $display("function action %b %0d", fnAct, fnRuns);
  end
endmodule

// CHECK: whole 1 1
// CHECK-NEXT: bits 0010 1
// CHECK-NEXT: ref 1 1
// CHECK-NEXT: action 0 1
// CHECK-NEXT: function action 0 1
