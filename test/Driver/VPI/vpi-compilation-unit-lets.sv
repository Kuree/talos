// RUN: talos --std=1800-2023 --top=top --vpi=read -O0 -emit-sim %S/Inputs/compilation-unit-lets-other.sv %s -o %t.read.mlir
// RUN: env TALOS_TEST_INPUT=%t.read.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.CompilationUnitLetsRead
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 -emit-sim %S/Inputs/compilation-unit-lets-other.sv %s -o %t.full.mlir
// RUN: env TALOS_TEST_INPUT=%t.full.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.CompilationUnitLetsWritable
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 --execution-tier=native %S/Inputs/compilation-unit-lets-other.sv %s -o %t.native
// RUN: %t.native
// RUN: talos --std=1800-2023 --top=top --vpi=off -O3 --execution-tier=bytecode %S/Inputs/compilation-unit-lets-other.sv %s -o %t.off
// RUN: %t.off

localparam int BASE = 1;
let unit_closed() = BASE + 4;
let unit_direct() = BASE;
let unit_sum(int left, int right = BASE, untyped extra = 1) =
  left + right + extra;
let unit_echo(untyped x) = x;
let unit_template(untyped first, untyped second = first,
                  int mix = second + BASE) = first ? first + mix : -second;
event unit_event;
let unit_is_same(untyped candidate) = candidate == unit_event;

package let_pkg;
  let from_package() = 17;
endpackage

module top;
  let module_let(int v = 5) = v + 1;
  other_scope other();
  initial begin
    if (unit_closed() != 5 || unit_direct() != 1 || unit_sum(2) != 4 ||
        module_let() != 6 || let_pkg::from_package() != 17 ||
        other.check_values() != 12 || unit_echo(4) != 4 ||
        unit_template(2) != 5 || other.check_template() != 6 ||
        !unit_is_same(unit_event))
      $fatal;
    $finish;
  end
endmodule
