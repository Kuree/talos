// RUN: %split-file %s %t
// RUN: talos -emit-talos %t/a.sv %t/b.sv | FileCheck %s --check-prefix=SLANG
// RUN: talos -emit-talos %t/a.sv %t/b.sv | talos-opt --finalize-talos-ast '--lower-talos-to-sim=opt-level=0' | FileCheck %s --implicit-check-not='scope = "$class' --implicit-check-not='scope = "f.$shadow'

// Both compilation units declare class Item and function f, and the unnamed
// block of top declares an x, which cannot be referenced hierarchically (IEEE
// 1800-2023 9.3.4). Their compiler paths get private components (ClassPath.h),
// and the importer records the authored spelling next to each such path.
// %m, the default report of a failed assertion and design images print that
// spelling. Text inside a class string parameter is authored, even where it
// spells a private component.

// SLANG-DAG: talos.sv.symbol.subroutine @{{[^ ]*}} <{display_hierarchical_name = "Item::hi", hierarchical_name = "$class.u1.Item::hi"
// SLANG-DAG: talos.sv.symbol.subroutine @{{[^ ]*}} <{display_hierarchical_name = "Item::hi", hierarchical_name = "$class.u2.Item::hi"
// SLANG-DAG: display_hierarchical_name = "f", hierarchical_name = "f.$shadow.0"
// SLANG-DAG: display_hierarchical_name = "top.x", hierarchical_name = "top.x.$shadow.1"
// SLANG-DAG: system_scope_display_path = "Item::hi", system_scope_path = "$class.u1.Item::hi"
// SLANG-DAG: system_scope_display_path = "f", system_scope_path = "f.$shadow.0"
// SLANG-DAG: talos.sv.statement.block <{block_display_path = "Item::hi.nb", block_path = "$class.u1.Item::hi.nb"

// CHECK: simulation.display_paths = {
// CHECK-SAME: "$class.u1.Item::hi" = "Item::hi"
// CHECK-SAME: "$class.u1.Item::hi.nb" = "Item::hi.nb"
// CHECK-SAME: "$class.u2.Item::hi" = "Item::hi"
// CHECK-SAME: f.$shadow.0 = "f"
// CHECK-SAME: top.x.$shadow.1 = "top.x"
// CHECK-DAG: scope = "Item::hi"
// CHECK-DAG: scope = "Item::hi.nb"
// CHECK-DAG: scope = "f"
// CHECK-DAG: scope = "C#(\22a.$shadow.1.b\22)::hi"
// CHECK-DAG: scope = "C#(\22p\\q\22)::hi"

//--- a.sv
class Item;
  static function void hi();
    $display("%m");
    assert (0);
    begin : nb
      $display("%m");
    end
  endfunction
endclass
class C #(string S = "d");
  static function void hi();
    $display("%m");
  endfunction
endclass
function automatic void f();
  $display("%m");
  assert (0);
endfunction
module top;
  other o();
  int x;
  initial begin
    int x;
    x = 1;
    Item::hi();
    f();
    C#("a.$shadow.1.b")::hi();
    C#("p\\q")::hi();
  end
endmodule

//--- b.sv
class Item;
  static function void hi();
    $display("%m");
  endfunction
endclass
function automatic void f();
  $display("%m");
  assert (0);
endfunction
module other;
  initial begin
    Item::hi();
    f();
  end
endmodule
