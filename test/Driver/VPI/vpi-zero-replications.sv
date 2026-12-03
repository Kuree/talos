// RUN: talos --std=1800-2023 --top=top --vpi=read -O0 -emit-sim %s -o %t.read.mlir
// RUN: env TALOS_TEST_INPUT=%t.read.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.ZeroReplicationsRead
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 -emit-sim %s -o %t.full.mlir
// RUN: env TALOS_TEST_INPUT=%t.full.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.ZeroReplicationsWritable
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 --execution-tier=native %s -o %t.native
// RUN: %t.native
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode

let nested_zero(untyped data) = {1'b1, {0{{0{data}}, 1'b1}}};

module top;
  logic [3:0] ignored = 4'bx01z;
  logic [1:0] two;
  logic [2:0] result;
  logic once;
  int calls = 0;

  function automatic logic count_eval();
    calls++;
    return 1'b1;
  endfunction

  initial begin : check
    two = {{0{1'b1}}, 2'b10};
    if (two !== 2'b10) $fatal;
    result = {2'b10, nested_zero(ignored)};
    if (result !== 3'b101) $fatal;
    two = {{{0{1'b0}}, 2'b10}{1'b1}};
    if (two !== 2'b11) $fatal;
    once = {{0{count_eval()}}, 1'b1};
    if (once !== 1'b1 || calls != 1) $fatal;
    $finish;
  end
endmodule
