// RUN: talos --std=1800-2023 --top=top --vpi=read -O0 -emit-sim %s -o %t.read.mlir
// RUN: env TALOS_TEST_INPUT=%t.read.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.LetFillLiterals
// RUN: talos --std=1800-2023 --top=top --vpi=full --two-state -O3 -emit-sim %s -o %t.two.mlir
// RUN: env TALOS_TEST_INPUT=%t.two.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.LetFillLiteralsTwoState
// RUN: talos --std=1800-2023 --top=top --vpi=full --execution-tier=native %s -o %t.native
// RUN: %t.native

let keep_bits(untyped value) = value & '1;
let add_zero(untyped value) = value | '0;
let select_unknown(untyped enable) = enable ? 'X : 'Z;
let default_mask(int input_value, int mask = input_value & '1) = mask;

module top;
  logic [9:0] word;
  initial begin : check
    word = '1;
    if (word !== 10'b1111111111) $fatal;
    if (keep_bits(10'h2d5) != 10'h2d5) $fatal;
    if (add_zero(10'h2d5) != 10'h2d5) $fatal;
    if (default_mask(35) != 35) $fatal;
    word = select_unknown(1);
    if (word !== 10'bxxxxxxxxxx) $fatal;
    word = select_unknown(0);
    if (word !== 10'bzzzzzzzzzz) $fatal;
    $finish;
  end
endmodule
