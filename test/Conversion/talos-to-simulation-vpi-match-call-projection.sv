// RUN: talos -emit-slang %s | talos-opt --convert-slang-to-talos \
// RUN:   '--lower-talos-to-sim=vpi=full opt-level=0' | FileCheck %s

// IEEE 1800-2023 16.11 and 37.54: subroutine calls attached to a sequence
// match are the match items of its projection, in source order. Each is the
// call occurrence its executable match action already has.
module top;
  logic clk = 0, a = 1;
  task automatic record_task(input int value);
  endtask
  function automatic void record_function(input int value);
  endfunction
  c_actions: cover sequence (@(posedge clk)
      (a, record_task(21), record_function(22), $display("matched")));
endmodule

// CHECK: simulation.vpi_call.decl @[[TASK:[^ ]+]] {{.*}} type 60 name "record_task" {{.*}}<{is_match_item}>
// CHECK: simulation.vpi_call.decl @[[FUNCTION:[^ ]+]] {{.*}} type 19 name "record_function" {{.*}}<{is_match_item}>
// CHECK: simulation.vpi_call.decl @[[DISPLAY:[^ ]+]] {{.*}} type 57 name "$display" {{.*}}<{is_match_item}>
// CHECK: simulation.vpi_relation.decl <kind = symbol, symbol = @[[SUBJECT:[^>]+]]> selector 741 iterate ordinal 0 to <kind = symbol, symbol = @[[TASK]]>
// CHECK: simulation.vpi_relation.decl <kind = symbol, symbol = @[[SUBJECT]]> selector 741 iterate ordinal 1 to <kind = symbol, symbol = @[[FUNCTION]]>
// CHECK: simulation.vpi_relation.decl <kind = symbol, symbol = @[[SUBJECT]]> selector 741 iterate ordinal 2 to <kind = symbol, symbol = @[[DISPLAY]]>
