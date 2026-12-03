// RUN: talos --std=1800-2023 --top=top --vpi=read -O0 -emit-sim %s -o %t.read.mlir
// RUN: env TALOS_TEST_INPUT=%t.read.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.LetConcatenationsRead
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 -emit-sim %s -o %t.full.mlir
// RUN: env TALOS_TEST_INPUT=%t.full.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.LetConcatenationsWritable
// RUN: talos --std=1800-2023 --top=top --vpi=full --execution-tier=native %s -o %t.native
// RUN: %t.native

let pack_fields(int copies, untyped left, untyped right) =
  {1'b1, {copies + 1 {left, {right}}}, 1'b0};
let default_word(int copies, untyped data,
                 logic [5:0] combined = {copies{data, 1'b1}}) = combined;
let zero_tail(untyped data) = {{0{data}}, 1'b1};

module top;
  logic [7:0] packed_word;
  initial begin : check
    packed_word = pack_fields(1, 2'b10, 1'b1);
    if (packed_word !== 8'b11011010) $fatal;
    if (default_word(2, 2'b10) !== 6'b101101) $fatal;
    if (zero_tail(4'b1111) !== 1'b1) $fatal;
    $finish;
  end
endmodule
