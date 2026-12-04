// RUN: %talos --std=1800-2023 --coverage=functional -emit-talos %s | talos-opt '--test-talos-edit-attributes=replace-from="\"Item::cg\"" replace-to="\"$class.u1.Item::cg\""' '--test-talos-edit-attributes=match="{hierarchical_name = \"$class.u1.Item::cg\"}" set="{display_hierarchical_name = \"Item::cg\"}"' '--lower-talos-to-sim=opt-level=0' '--test-talos-set-module-attributes=attrs="{llvm.data_layout = \"e-m:e-p:64:64-i64:64-n8:16:32:64-S128\", llvm.target_triple = \"x86_64-unknown-linux-gnu\"}"' -o %t.mlir
// RUN: talos-opt %t.mlir --test-talos-print-coverage-schema -o /dev/null 2>&1 | FileCheck %s --implicit-check-not='$class'

// The edits give the class property of an embedded covergroup (IEEE 1800-2023
// 19.4) the private discriminator of a class declared in several compilation
// units (ClassPath.h), next to the authored spelling that the importer records
// for such a path. The covergroup type keeps its authored hierarchy. (Two
// compilation units that each embed a covergroup in a class of one name do not
// compile yet: their coverage schemas collide.)

// CHECK: functional_type id={{[0-9]+}} name=cg language=2023 hierarchy=Item::cg

class Item;
  int v;
  covergroup cg;
    cp: coverpoint v { bins one = {1}; }
  endgroup
  function new;
    cg = new;
  endfunction
endclass

module top;
  Item item;
  initial begin
    item = new;
    item.v = 1;
    item.cg.sample();
  end
endmodule
