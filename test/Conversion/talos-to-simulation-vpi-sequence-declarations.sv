// RUN: talos -emit-slang --std=1800-2023 %s | talos-opt --convert-slang-to-talos '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module top;
  logic clk, a;
  logic [3:0] first;
  typedef logic [3:0] word;
  sequence declared(untyped raw, word typed = 4'd7, local input int i = 4,
                    local output int o, local inout int io);
    a;
  endsequence
  sequence plain;
    a ##1 a;
  endsequence
  sequence with_default(int expected = 1);
    int first = expected, second = first + 1;
    var type(first) typed_from_local = 2;
    var type(expected) typed_from_formal = 3;
    second ##1 a;
  endsequence
  plain_cover: cover sequence (@(posedge clk) plain);
endmodule

// IEEE 1800-2023 37.53. Preserve the declaration's formal order, local
// directions, typedef identity and default syntax independently of any call.
// CHECK: simulation.vpi_object.anchor @[[DECL:[a-zA-Z_0-9]+]] {{.*}} type 661 {{.*}} hierarchy "top.declared"
// CHECK: simulation.vpi_object.anchor @[[PLAIN:[a-zA-Z_0-9]+]] {{.*}} type 661 {{.*}} hierarchy "top.plain"
// CHECK: simulation.vpi_object.anchor @[[WITH_DEFAULT:[a-zA-Z_0-9]+]] {{.*}} type 661 {{.*}} hierarchy "top.with_default"
// CHECK: type 679 in 1 parent @[[DECL]] ordinal 0 hierarchy "" debug "raw" {{[{]}}vpi_properties = {{.*}}selector = 20 : i32, value = 5 : i32
// CHECK: simulation.vpi_object.anchor @[[TYPED:[a-zA-Z_0-9]+]] {{.*}} type 679 in 1 parent @[[DECL]] ordinal 1 hierarchy "" debug "typed" {{.*}}typedefAliases = [@{{.*}}]{{.*}}selector = 20 : i32, value = 5 : i32
// CHECK: simulation.vpi_expression.decl {{.*}}owned_by <kind = symbol, symbol = @[[TYPED]]> selector 102 handle ordinal 0 {{.*}}value = [7 : i4
// CHECK: simulation.vpi_object.anchor @[[INPUT:[a-zA-Z_0-9]+]] {{.*}} type 679 in 1 parent @[[DECL]] ordinal 2 hierarchy "" debug "i" {{.*}}selector = 20 : i32, value = 1 : i32
// CHECK: simulation.vpi_expression.decl {{.*}}owned_by <kind = symbol, symbol = @[[INPUT]]> selector 102 handle ordinal 0 {{.*}}value = [4 : i32
// CHECK: type 679 in 1 parent @[[DECL]] ordinal 3 hierarchy "" debug "o" {{.*}}selector = 20 : i32, value = 2 : i32
// CHECK: type 679 in 1 parent @[[DECL]] ordinal 4 hierarchy "" debug "io" {{.*}}selector = 20 : i32, value = 3 : i32
// CHECK: simulation.vpi_expression.decl {{.*}}type 39 in 1 owned_by <kind = symbol, symbol = @[[PLAIN]]> selector 102 handle ordinal 0 <{op_type = 54 : i32
// CHECK: type 679 in 1 parent @[[WITH_DEFAULT]] ordinal 0 hierarchy "" debug "expected"
// CHECK: type 612 in 1 parent @[[WITH_DEFAULT]] ordinal 1 hierarchy "" debug "first"
// CHECK: simulation.vpi_object.anchor @[[SECOND:[a-zA-Z_0-9]+]] {{.*}} type 612 in 1 parent @[[WITH_DEFAULT]] ordinal 2 hierarchy "" debug "second"
// CHECK: type 612 in 1 parent @[[WITH_DEFAULT]] ordinal 3 hierarchy "" debug "typed_from_local"
// CHECK: type 612 in 1 parent @[[WITH_DEFAULT]] ordinal 4 hierarchy "" debug "typed_from_formal"
// CHECK: simulation.vpi_expression.decl @[[BODY:[a-zA-Z_0-9]+]] {{.*}}type 39 {{.*}}owned_by <kind = symbol, symbol = @[[WITH_DEFAULT]]> selector 102 handle ordinal 0 <{op_type = 54 : i32
// CHECK: simulation.vpi_relation.decl <kind = symbol, symbol = @[[BODY]]> selector 97 iterate ordinal 0 to <kind = symbol, symbol = @[[SECOND]]>
