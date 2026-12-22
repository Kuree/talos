// RUN: talos -O0 --vpi=off %s -o %t.native
// RUN: %t.native > %t.native.out
// RUN: talos -O0 --vpi=off --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode > %t.bytecode.out
// RUN: diff -u %t.bytecode.out %t.native.out
// RUN: FileCheck %s < %t.native.out

module native_vector_inertial_delay;
  logic [3:0] source = 0;
  wire [3:0] #5 net_delayed;
  wire [3:0] #5 assignment_delayed = source;
  assign net_delayed = source;

  initial begin
    #2 source = 1;
    #4 source = 2;
    #4 source = 3;
    // Bits 3:2 fall at 5 and bit 1 rises at 11. Each earlier event for
    // bit 0 is replaced. Its last rise and the vector assignment are due at 15.
    #2 begin
      assert (net_delayed === 4'b001x) else $fatal;
      assert (assignment_delayed === 4'bxxxx) else $fatal;
    end
    #5 begin
      assert (net_delayed === 3) else $fatal;
      assert (assignment_delayed === 3) else $fatal;
    end
    $display("vector inertial delay passed");
  end

  // CHECK: vector inertial delay passed
endmodule
