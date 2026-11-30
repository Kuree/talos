// RUN: talos-opt %s '--lower-talos-to-sim=vpi=full opt-level=0' --mlir-print-debuginfo -o %t
// RUN: env TALOS_TEST_INPUT=%t %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.ConcatBounds:VPIConstantEvaluation.Concatenations
// RUN: talos-opt %s '--lower-talos-to-sim=vpi=full opt-level=3' --mlir-print-debuginfo -o %t.opt
// RUN: env TALOS_TEST_INPUT=%t.opt %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.ConcatBounds
// RUN: talos-opt %t.opt --convert-talos-sim-processes-to-llvm-coroutines -o /dev/null
// Concatenations and replications remain source operations when proving bounds.
!int = !talos.integral<32, true, false, 31 : 0, int>
!l2 = !talos.integral<2, false, true, 1 : 0, logic>
!u1 = !talos.integral<1, false, false, 0 : 0, bit>
!u2 = !talos.integral<2, false, false, 1 : 0, bit>
!u3 = !talos.integral<3, false, false, 2 : 0, bit>
!u4 = !talos.integral<4, false, false, 3 : 0, bit>
!u8 = !talos.integral<8, false, false, 7 : 0, bit>
!u32 = !talos.integral<32, false, false, 31 : 0, bit>
!u64 = !talos.integral<64, false, false, 63 : 0, bit>
!u67 = !talos.integral<67, false, false, 66 : 0, bit>
module attributes {llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8", llvm.target_triple = "x86_64-unknown-linux-gnu"} {
  talos.sv.symbol.definition @source <{node_id = 99 : i64, name = "source", hierarchical_name = "source", definition_kind = 0 : i32}> {}
  talos.sv.symbol.definition @shared <{node_id = 100 : i64, name = "shared", hierarchical_name = "shared", definition_kind = 0 : i32}> {}
  talos.sv.symbol.root @root <{node_id = 98 : i64, name = "$root", hierarchical_name = "$root"}> {
    talos.sv.symbol.instance @top <{node_id = 61 : i64, name = "top", hierarchical_name = "top", referenced_symbol = @source, referenced_path = "source", is_uninstantiated = false}> {
      talos.sv.symbol.instance_body @body <{node_id = 60 : i64, name = "source", hierarchical_name = "top"}> {
        talos.sv.symbol.variable @a <{node_id = 1 : i64, name = "a", hierarchical_name = "top.a", lifetime = 1 : i32, semantic_type = !u8}> {} loc("concat_bounds.sv":1:1)
        talos.sv.symbol.variable @base <{node_id = 2 : i64, name = "base", hierarchical_name = "top.base", lifetime = 1 : i32, semantic_type = !int}> {} loc("concat_bounds.sv":1:1)
        talos.sv.symbol.variable @part <{node_id = 3 : i64, name = "part", hierarchical_name = "top.part", lifetime = 1 : i32, semantic_type = !u4}> {} loc("concat_bounds.sv":1:1)
        talos.sv.symbol.variable @indexed <{node_id = 4 : i64, name = "indexed", hierarchical_name = "top.indexed", lifetime = 1 : i32, semantic_type = !u4}> {} loc("concat_bounds.sv":1:1)
        talos.sv.symbol.variable @repeat <{node_id = 5 : i64, name = "repeat", hierarchical_name = "top.repeat", lifetime = 1 : i32, semantic_type = !u8}> {} loc("concat_bounds.sv":1:1)
        talos.sv.symbol.variable @wide <{node_id = 6 : i64, name = "wide", hierarchical_name = "top.wide", lifetime = 1 : i32, semantic_type = !u4}> {} loc("concat_bounds.sv":1:1)
        talos.sv.symbol.procedural_block @init_part <{node_id = 20 : i64, hierarchical_name = "top", procedure_kind = 0 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 19 : i64}> {
            talos.sv.expression.assignment <{node_id = 18 : i64, semantic_type = !u4, assignment_kind = 0 : i32}> {
              talos.sv.expression.named_value <{node_id = 17 : i64, semantic_type = !u4, referenced_symbol = @root::@top::@body::@part, referenced_path = "top.part"}> {} loc("concat_bounds.sv":10:1)
              talos.sv.expression.range_select <{node_id = 16 : i64, semantic_type = !u4, selection_kind = 0 : i32}> {
                talos.sv.expression.named_value <{node_id = 15 : i64, semantic_type = !u8, referenced_symbol = @root::@top::@body::@a, referenced_path = "top.a"}> {} loc("concat_bounds.sv":10:1)
                talos.sv.expression.concatenation <{node_id = 11 : i64, semantic_type = !u4}> attributes {folded_constant = "7"} {
                  talos.sv.expression.integer_literal <{node_id = 7 : i64, semantic_type = !u1, constant_value = "0"}> {} loc("concat_bounds.sv":10:1)
                  talos.sv.expression.integer_literal <{node_id = 8 : i64, semantic_type = !u1, constant_value = "1"}> {} loc("concat_bounds.sv":10:1)
                  talos.sv.expression.integer_literal <{node_id = 9 : i64, semantic_type = !u1, constant_value = "1"}> {} loc("concat_bounds.sv":10:1)
                  talos.sv.expression.integer_literal <{node_id = 10 : i64, semantic_type = !u1, constant_value = "1"}> {} loc("concat_bounds.sv":10:1)
                } loc("concat_bounds.sv":10:1)
                talos.sv.expression.concatenation <{node_id = 14 : i64, semantic_type = !u3}> attributes {folded_constant = "4"} {
                  talos.sv.expression.integer_literal <{node_id = 12 : i64, semantic_type = !u1, constant_value = "1"}> {} loc("concat_bounds.sv":10:1)
                  talos.sv.expression.integer_literal <{node_id = 13 : i64, semantic_type = !u2, constant_value = "0"}> {} loc("concat_bounds.sv":10:1)
                } loc("concat_bounds.sv":10:1)
              } loc("concat_bounds.sv":10:1)
            } loc("concat_bounds.sv":10:1)
          } loc("concat_bounds.sv":10:1)
        } loc("concat_bounds.sv":10:1)
        talos.sv.symbol.procedural_block @init_indexed <{node_id = 34 : i64, hierarchical_name = "top", procedure_kind = 0 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 33 : i64}> {
            talos.sv.expression.assignment <{node_id = 32 : i64, semantic_type = !u4, assignment_kind = 0 : i32}> {
              talos.sv.expression.named_value <{node_id = 31 : i64, semantic_type = !u4, referenced_symbol = @root::@top::@body::@indexed, referenced_path = "top.indexed"}> {} loc("concat_bounds.sv":20:1)
              talos.sv.expression.range_select <{node_id = 30 : i64, semantic_type = !u4, selection_kind = 1 : i32}> {
                talos.sv.expression.named_value <{node_id = 29 : i64, semantic_type = !u8, referenced_symbol = @root::@top::@body::@a, referenced_path = "top.a"}> {} loc("concat_bounds.sv":20:1)
                talos.sv.expression.named_value <{node_id = 28 : i64, semantic_type = !int, referenced_symbol = @root::@top::@body::@base, referenced_path = "top.base"}> {} loc("concat_bounds.sv":20:1)
                talos.sv.expression.binary_op <{node_id = 27 : i64, semantic_type = !u32, operator_kind = 0 : i32}> attributes {folded_constant = "4"} {
                  talos.sv.expression.conversion <{node_id = 25 : i64, semantic_type = !u32}> attributes {is_implicit = true, is_const_cast = false} {
                    talos.sv.expression.replication <{node_id = 24 : i64, semantic_type = !u2}> attributes {folded_constant = "3"} {
                      talos.sv.expression.integer_literal <{node_id = 21 : i64, semantic_type = !l2, constant_value = "2"}> {} loc("concat_bounds.sv":20:1)
                      talos.sv.expression.concatenation <{node_id = 23 : i64, semantic_type = !u1}> {
                        talos.sv.expression.integer_literal <{node_id = 22 : i64, semantic_type = !u1, constant_value = "1"}> {} loc("concat_bounds.sv":20:1)
                      } loc("concat_bounds.sv":20:1)
                    } loc("concat_bounds.sv":20:1)
                  } loc("concat_bounds.sv":20:1)
                  talos.sv.expression.integer_literal <{node_id = 26 : i64, semantic_type = !u32, constant_value = "1"}> {} loc("concat_bounds.sv":20:1)
                } loc("concat_bounds.sv":20:1)
              } loc("concat_bounds.sv":20:1)
            } loc("concat_bounds.sv":20:1)
          } loc("concat_bounds.sv":20:1)
        } loc("concat_bounds.sv":20:1)
        talos.sv.symbol.procedural_block @init_repeat <{node_id = 47 : i64, hierarchical_name = "top", procedure_kind = 0 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 46 : i64}> {
            talos.sv.expression.assignment <{node_id = 45 : i64, semantic_type = !u8, assignment_kind = 0 : i32}> {
              talos.sv.expression.named_value <{node_id = 44 : i64, semantic_type = !u8, referenced_symbol = @root::@top::@body::@repeat, referenced_path = "top.repeat"}> {} loc("concat_bounds.sv":30:1)
              talos.sv.expression.replication <{node_id = 43 : i64, semantic_type = !u8}> {
                talos.sv.expression.concatenation <{node_id = 41 : i64, semantic_type = !u2}> attributes {folded_constant = "2"} {
                  talos.sv.expression.integer_literal <{node_id = 39 : i64, semantic_type = !u1, constant_value = "1"}> {} loc("concat_bounds.sv":30:1)
                  talos.sv.expression.integer_literal <{node_id = 40 : i64, semantic_type = !u1, constant_value = "0"}> {} loc("concat_bounds.sv":30:1)
                } loc("concat_bounds.sv":30:1)
                talos.sv.expression.concatenation <{node_id = 42 : i64, semantic_type = !u4}> {
                  talos.sv.expression.range_select <{node_id = 38 : i64, semantic_type = !u4, selection_kind = 0 : i32}> {
                    talos.sv.expression.named_value <{node_id = 37 : i64, semantic_type = !u8, referenced_symbol = @root::@top::@body::@a, referenced_path = "top.a"}> {} loc("concat_bounds.sv":30:1)
                    talos.sv.expression.integer_literal <{node_id = 35 : i64, semantic_type = !int, constant_value = "3"}> {} loc("concat_bounds.sv":30:1)
                    talos.sv.expression.integer_literal <{node_id = 36 : i64, semantic_type = !int, constant_value = "0"}> {} loc("concat_bounds.sv":30:1)
                  } loc("concat_bounds.sv":30:1)
                } loc("concat_bounds.sv":30:1)
              } loc("concat_bounds.sv":30:1)
            } loc("concat_bounds.sv":30:1)
          } loc("concat_bounds.sv":30:1)
        } loc("concat_bounds.sv":30:1)
        talos.sv.symbol.procedural_block @init_wide <{node_id = 59 : i64, hierarchical_name = "top", procedure_kind = 0 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 58 : i64}> {
            talos.sv.expression.assignment <{node_id = 57 : i64, semantic_type = !u4, assignment_kind = 0 : i32}> {
              talos.sv.expression.named_value <{node_id = 56 : i64, semantic_type = !u4, referenced_symbol = @root::@top::@body::@wide, referenced_path = "top.wide"}> {} loc("concat_bounds.sv":40:1)
              talos.sv.expression.range_select <{node_id = 55 : i64, semantic_type = !u4, selection_kind = 0 : i32}> {
                talos.sv.expression.named_value <{node_id = 54 : i64, semantic_type = !u8, referenced_symbol = @root::@top::@body::@a, referenced_path = "top.a"}> {} loc("concat_bounds.sv":40:1)
                talos.sv.expression.concatenation <{node_id = 50 : i64, semantic_type = !u67}> attributes {folded_constant = "7"} {
                  talos.sv.expression.integer_literal <{node_id = 48 : i64, semantic_type = !u64, constant_value = "0"}> {} loc("concat_bounds.sv":40:1)
                  talos.sv.expression.integer_literal <{node_id = 49 : i64, semantic_type = !u3, constant_value = "7"}> {} loc("concat_bounds.sv":40:1)
                } loc("concat_bounds.sv":40:1)
                talos.sv.expression.concatenation <{node_id = 53 : i64, semantic_type = !u3}> attributes {folded_constant = "4"} {
                  talos.sv.expression.integer_literal <{node_id = 51 : i64, semantic_type = !u1, constant_value = "1"}> {} loc("concat_bounds.sv":40:1)
                  talos.sv.expression.integer_literal <{node_id = 52 : i64, semantic_type = !u2, constant_value = "0"}> {} loc("concat_bounds.sv":40:1)
                } loc("concat_bounds.sv":40:1)
              } loc("concat_bounds.sv":40:1)
            } loc("concat_bounds.sv":40:1)
          } loc("concat_bounds.sv":40:1)
        } loc("concat_bounds.sv":40:1)
      }
    }
    talos.sv.symbol.instance @left <{node_id = 79 : i64, name = "left", hierarchical_name = "left", referenced_symbol = @shared, referenced_path = "shared", is_uninstantiated = false}> {
      talos.sv.symbol.instance_body @body <{node_id = 78 : i64, name = "shared", hierarchical_name = "left"}> {
        talos.sv.symbol.parameter @N <{node_id = 62 : i64, name = "N", hierarchical_name = "left.N", constant_value = "1", semantic_type = !u1}> {} loc("concat_bounds.sv":50:1)
        talos.sv.symbol.variable @a <{node_id = 63 : i64, name = "a", hierarchical_name = "left.a", lifetime = 1 : i32, semantic_type = !u8}> {} loc("concat_bounds.sv":50:1)
        talos.sv.symbol.variable @part <{node_id = 64 : i64, name = "part", hierarchical_name = "left.part", lifetime = 1 : i32, semantic_type = !u4}> {} loc("concat_bounds.sv":50:1)
        talos.sv.symbol.procedural_block @init_part <{node_id = 77 : i64, hierarchical_name = "left", procedure_kind = 0 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 76 : i64}> {
            talos.sv.expression.assignment <{node_id = 75 : i64, semantic_type = !u4, assignment_kind = 0 : i32}> {
              talos.sv.expression.named_value <{node_id = 74 : i64, semantic_type = !u4, referenced_symbol = @root::@left::@body::@part, referenced_path = "left.part"}> {} loc("concat_bounds.sv":50:1)
              talos.sv.expression.range_select <{node_id = 73 : i64, semantic_type = !u4, selection_kind = 0 : i32}> {
                talos.sv.expression.named_value <{node_id = 72 : i64, semantic_type = !u8, referenced_symbol = @root::@left::@body::@a, referenced_path = "left.a"}> {} loc("concat_bounds.sv":50:1)
                talos.sv.expression.concatenation <{node_id = 67 : i64, semantic_type = !u3}> attributes {folded_constant = "5"} {
                  talos.sv.expression.integer_literal <{node_id = 65 : i64, semantic_type = !u2, constant_value = "2"}> {} loc("concat_bounds.sv":50:1)
                  talos.sv.expression.named_value <{node_id = 66 : i64, semantic_type = !u1, referenced_symbol = @root::@left::@body::@N, referenced_path = "left.N"}> {} loc("concat_bounds.sv":50:1)
                } loc("concat_bounds.sv":50:1)
                talos.sv.expression.binary_op <{node_id = 71 : i64, semantic_type = !u32, operator_kind = 0 : i32}> attributes {folded_constant = "2"} {
                  talos.sv.expression.conversion <{node_id = 69 : i64, semantic_type = !u32}> attributes {is_implicit = true, is_const_cast = false} {
                    talos.sv.expression.named_value <{node_id = 68 : i64, semantic_type = !u1, referenced_symbol = @root::@left::@body::@N, referenced_path = "left.N"}> {} loc("concat_bounds.sv":50:1)
                  } loc("concat_bounds.sv":50:1)
                  talos.sv.expression.integer_literal <{node_id = 70 : i64, semantic_type = !u32, constant_value = "1"}> {} loc("concat_bounds.sv":50:1)
                } loc("concat_bounds.sv":50:1)
              } loc("concat_bounds.sv":50:1)
            } loc("concat_bounds.sv":50:1)
          } loc("concat_bounds.sv":50:1)
        } loc("concat_bounds.sv":50:1)
      }
    }
    talos.sv.symbol.instance @right <{node_id = 97 : i64, name = "right", hierarchical_name = "right", referenced_symbol = @shared, referenced_path = "shared", is_uninstantiated = false}> {
      talos.sv.symbol.instance_body @body <{node_id = 96 : i64, name = "shared", hierarchical_name = "right"}> {
        talos.sv.symbol.parameter @N <{node_id = 80 : i64, name = "N", hierarchical_name = "right.N", constant_value = "0", semantic_type = !u1}> {} loc("concat_bounds.sv":50:1)
        talos.sv.symbol.variable @a <{node_id = 81 : i64, name = "a", hierarchical_name = "right.a", lifetime = 1 : i32, semantic_type = !u8}> {} loc("concat_bounds.sv":50:1)
        talos.sv.symbol.variable @part <{node_id = 82 : i64, name = "part", hierarchical_name = "right.part", lifetime = 1 : i32, semantic_type = !u4}> {} loc("concat_bounds.sv":50:1)
        talos.sv.symbol.procedural_block @init_part <{node_id = 95 : i64, hierarchical_name = "right", procedure_kind = 0 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 94 : i64}> {
            talos.sv.expression.assignment <{node_id = 93 : i64, semantic_type = !u4, assignment_kind = 0 : i32}> {
              talos.sv.expression.named_value <{node_id = 92 : i64, semantic_type = !u4, referenced_symbol = @root::@right::@body::@part, referenced_path = "right.part"}> {} loc("concat_bounds.sv":50:1)
              talos.sv.expression.range_select <{node_id = 91 : i64, semantic_type = !u4, selection_kind = 0 : i32}> {
                talos.sv.expression.named_value <{node_id = 90 : i64, semantic_type = !u8, referenced_symbol = @root::@right::@body::@a, referenced_path = "right.a"}> {} loc("concat_bounds.sv":50:1)
                talos.sv.expression.concatenation <{node_id = 85 : i64, semantic_type = !u3}> attributes {folded_constant = "4"} {
                  talos.sv.expression.integer_literal <{node_id = 83 : i64, semantic_type = !u2, constant_value = "2"}> {} loc("concat_bounds.sv":50:1)
                  talos.sv.expression.named_value <{node_id = 84 : i64, semantic_type = !u1, referenced_symbol = @root::@right::@body::@N, referenced_path = "right.N"}> {} loc("concat_bounds.sv":50:1)
                } loc("concat_bounds.sv":50:1)
                talos.sv.expression.binary_op <{node_id = 89 : i64, semantic_type = !u32, operator_kind = 0 : i32}> attributes {folded_constant = "1"} {
                  talos.sv.expression.conversion <{node_id = 87 : i64, semantic_type = !u32}> attributes {is_implicit = true, is_const_cast = false} {
                    talos.sv.expression.named_value <{node_id = 86 : i64, semantic_type = !u1, referenced_symbol = @root::@right::@body::@N, referenced_path = "right.N"}> {} loc("concat_bounds.sv":50:1)
                  } loc("concat_bounds.sv":50:1)
                  talos.sv.expression.integer_literal <{node_id = 88 : i64, semantic_type = !u32, constant_value = "1"}> {} loc("concat_bounds.sv":50:1)
                } loc("concat_bounds.sv":50:1)
              } loc("concat_bounds.sv":50:1)
            } loc("concat_bounds.sv":50:1)
          } loc("concat_bounds.sv":50:1)
        } loc("concat_bounds.sv":50:1)
      }
    }
  }
}
