// RUN: talos -O0 --vpi=off %s -o %t.native
// RUN: %t.native > %t.native.out
// RUN: talos -O0 --vpi=off --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode > %t.bytecode.out
// RUN: diff -u %t.bytecode.out %t.native.out
// RUN: FileCheck %s < %t.native.out

module assignment_pattern_comparison;
  typedef int int3_t[3];
  typedef int int_queue_t[$];
  typedef struct packed {
    logic [7:0] first;
    logic [7:0] second;
  } pair_t;

  int3_t fixed_array;
  int_queue_t queue;
  pair_t pair;

  initial begin
    fixed_array = '{10, 20, 30};
    queue = '{4, 5, 6};
    pair = '{first: 8'haa, second: 8'h55};

    assert (fixed_array == int3_t'{10, 20, 30});
    assert (int3_t'{10, 20, 30} == fixed_array);
    assert (fixed_array != int3_t'{10, 20, 31});
    assert (queue == int_queue_t'{4, 5, 6});
    assert (int_queue_t'{4, 5, 7} != queue);
    assert (pair == pair_t'{first: 8'haa, second: 8'h55});
    assert (pair_t'{first: 8'haa, second: 8'h54} != pair);
    $display("assignment pattern comparisons passed");
  end

  // CHECK: assignment pattern comparisons passed
endmodule
