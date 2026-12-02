// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 --compile-threads=1 -emit-sim %S/Inputs/compilation-unit-classes-other.sv %s -o %t.mlir
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 --compile-threads=4 -emit-sim %S/Inputs/compilation-unit-classes-other.sv %s -o %t.threaded.mlir
// RUN: cmp %t.mlir %t.threaded.mlir
// RUN: env TALOS_TEST_INPUT=%t.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.CompilationUnitClassIdentities
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 --execution-tier=bytecode %S/Inputs/compilation-unit-classes-other.sv %s -o %t.bytecode
// RUN: %t.bytecode
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 --execution-tier=native %S/Inputs/compilation-unit-classes-other.sv %s -o %t.native
// RUN: %t.native

program;
  class ProgramItem;
    int value = 25;
  endclass

  function automatic int program_value();
    ProgramItem item = new;
    return item.value;
  endfunction
endprogram

program own_program(output logic [31:0] result);
  initial result = program_value();
endprogram

class Item;
  int value;
  static int calls = 40;
  extern function int run(int amount);

  function new(int seed);
    value = seed;
  endfunction

  class Nested;
    int value = 7;
  endclass
endclass

function int Item::run(int amount);
  calls += amount;
  return value + calls;
endfunction

class Generic #(int P = 3);
  int value = P + 20;
endclass

module top;
  other_unit other();
  wire logic [31:0] first_program_value, second_program_value;
  other_program first_program(first_program_value);
  own_program second_program(second_program_value);
  initial begin
    automatic Item item = new(30);
    automatic Item::Nested nested_item = new;
    automatic Generic#(4) generic_item = new;
    automatic shared::Wrapper#(Item) wrapped = new;
    automatic shared::Outer#(shared::Wrapper#(Item)::Nested) outer_item = new;
    automatic shared::Label#("room.one::north\\") label = new;
    automatic shared::Label#("room.one::north\\")::Nested#("view.two::\"west\"")
        nested_label = new;
    automatic mailbox#(Item) channel = new(1);
    automatic std::weak_reference#(Item) weak_item = new(item);
    automatic Item received;
    if (!channel.try_put(item) || !channel.try_get(received) ||
        received != item || weak_item.get() != item)
      $fatal;
    if (label.value != 6 || nested_label.value != 9)
      $fatal;
    if (other.read_values() != 158)
      $fatal;
    if (item.run(2) + nested_item.value + generic_item.value + wrapped.run(20) +
        outer_item.run(200) != 323)
      $fatal;
    if (other.read_values() != 269 || wrapped.run(1) != 21 || outer_item.run(1) != 201)
      $fatal;
    #1;
    if (first_program_value != 15 || second_program_value != 25)
      $fatal;
    $finish;
  end
endmodule
