// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// Associative arrays with equivalent elements are equivalent (6.22.2), so that
// each of them can be assigned to the other (7.9.9), also as elements of a
// queue, a dynamic or a fixed array or of another associative array (7.6). The
// copy has each entry with its key, and the default value (7.9.11), which an
// empty copy of the source gives for any key.
//
//   typedef bit [7:0] A[string];
//   typedef bit [1:0][3:0] B[string];
//   A a, qa[$], fa[1], na[int];  bit [7:0] sa[string][$];
//   B b, fb[1], db[], nb[int];   bit [1:0][3:0] sb[string][$];
//   initial begin
//     b = a;  fb = qa;  db = fa;  nb = na;  sb = sa;
//   end
!int = !talos.integral<32, true, false, 31 : 0, int>
!bit = !talos.integral<1, false, false, 0 : 0, bit>
!byte = !talos.ranged_packed_array<7 : 0 x !bit>
!pair = !talos.ranged_packed_array<1 : 0 x !talos.ranged_packed_array<3 : 0 x !bit>>
!a = !talos.assoc<!talos.string, !byte, false>
!b = !talos.assoc<!talos.string, !pair, false>
!qa = !talos.queue<!a, 0>
!fa = !talos.ranged_unpacked_array<0 : 0 x !a>
!fb = !talos.ranged_unpacked_array<0 : 0 x !b>
!db = !talos.dynarray<!b>
!na = !talos.assoc<!int, !a, false>
!nb = !talos.assoc<!int, !b, false>
!sa = !talos.assoc<!talos.string, !talos.queue<!byte, 0>, false>
!sb = !talos.assoc<!talos.string, !talos.queue<!pair, 0>, false>
module {
  talos.sv.symbol.definition @top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @r <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @i <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @top}> {
      talos.sv.symbol.instance_body @m <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> {
        talos.sv.symbol.variable @a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 4 : i64, semantic_type = !a}> {}
        talos.sv.symbol.variable @b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 5 : i64, semantic_type = !b}> {}
        talos.sv.symbol.variable @qa <{hierarchical_name = "top.qa", lifetime = 1 : i32, name = "qa", node_id = 6 : i64, semantic_type = !qa}> {}
        talos.sv.symbol.variable @fa <{hierarchical_name = "top.fa", lifetime = 1 : i32, name = "fa", node_id = 7 : i64, semantic_type = !fa}> {}
        talos.sv.symbol.variable @fb <{hierarchical_name = "top.fb", lifetime = 1 : i32, name = "fb", node_id = 8 : i64, semantic_type = !fb}> {}
        talos.sv.symbol.variable @db <{hierarchical_name = "top.db", lifetime = 1 : i32, name = "db", node_id = 9 : i64, semantic_type = !db}> {}
        talos.sv.symbol.variable @na <{hierarchical_name = "top.na", lifetime = 1 : i32, name = "na", node_id = 10 : i64, semantic_type = !na}> {}
        talos.sv.symbol.variable @nb <{hierarchical_name = "top.nb", lifetime = 1 : i32, name = "nb", node_id = 11 : i64, semantic_type = !nb}> {}
        talos.sv.symbol.variable @sa <{hierarchical_name = "top.sa", lifetime = 1 : i32, name = "sa", node_id = 12 : i64, semantic_type = !sa}> {}
        talos.sv.symbol.variable @sb <{hierarchical_name = "top.sb", lifetime = 1 : i32, name = "sb", node_id = 13 : i64, semantic_type = !sb}> {}
        talos.sv.symbol.procedural_block @p <{hierarchical_name = "top", node_id = 14 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 15 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 16 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 17 : i64, semantic_type = !b}> {
                talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.b", referenced_symbol = @r::@i::@m::@b, semantic_type = !b}> {}
                talos.sv.expression.conversion <{node_id = 19 : i64, semantic_type = !b}> attributes {is_implicit = true} {
                  talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.a", referenced_symbol = @r::@i::@m::@a, semantic_type = !a}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 21 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 22 : i64, semantic_type = !fb}> {
                talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "top.fb", referenced_symbol = @r::@i::@m::@fb, semantic_type = !fb}> {}
                talos.sv.expression.conversion <{node_id = 24 : i64, semantic_type = !fb}> attributes {is_implicit = true} {
                  talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.qa", referenced_symbol = @r::@i::@m::@qa, semantic_type = !qa}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 26 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 27 : i64, semantic_type = !db}> {
                talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "top.db", referenced_symbol = @r::@i::@m::@db, semantic_type = !db}> {}
                talos.sv.expression.conversion <{node_id = 29 : i64, semantic_type = !db}> attributes {is_implicit = true} {
                  talos.sv.expression.named_value <{node_id = 30 : i64, referenced_path = "top.fa", referenced_symbol = @r::@i::@m::@fa, semantic_type = !fa}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 31 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 32 : i64, semantic_type = !nb}> {
                talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "top.nb", referenced_symbol = @r::@i::@m::@nb, semantic_type = !nb}> {}
                talos.sv.expression.conversion <{node_id = 34 : i64, semantic_type = !nb}> attributes {is_implicit = true} {
                  talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "top.na", referenced_symbol = @r::@i::@m::@na, semantic_type = !na}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 36 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 37 : i64, semantic_type = !sb}> {
                talos.sv.expression.named_value <{node_id = 38 : i64, referenced_path = "top.sb", referenced_symbol = @r::@i::@m::@sb, semantic_type = !sb}> {}
                talos.sv.expression.conversion <{node_id = 39 : i64, semantic_type = !sb}> attributes {is_implicit = true} {
                  talos.sv.expression.named_value <{node_id = 40 : i64, referenced_path = "top.sa", referenced_symbol = @r::@i::@m::@sa, semantic_type = !sa}> {}
                }
              }
            }
          }
        }
      }
    }
  }
}

// The string keys select bytes in the source and pairs in the copy.
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[A:.*]] = simulation.ref.load %{{.*}} : !simulation.ref<!simulation.assoc_array<!simulation.string, !simulation.packed_array<7 : 0 x i1>,
// CHECK: %[[B:.*]] = simulation.assoc.create
// CHECK: simulation.assoc.traverse %[[A]], %{{.*}} <{{{.*}}endpoint = true
// CHECK: %[[VALUE:.*]] = simulation.assoc.read %[[A]], %[[KEY:.*]] <{quiet}>
// CHECK: simulation.packed.flatten %[[VALUE]]
// CHECK: %[[PAIR:.*]] = simulation.packed.unflatten %{{.*}} : (i8) -> !simulation.packed_array<1 : 0 x !simulation.packed_array<3 : 0 x i1>>
// CHECK: simulation.assoc.write %[[B]], %[[KEY]], %[[PAIR]]
// CHECK: %[[HAS:.*]] = simulation.assoc.has_default %[[A]]
// CHECK: cf.cond_br %[[HAS]],
// CHECK: simulation.assoc.traverse %[[A]], %[[KEY]] <{{{.*}}endpoint = false
// CHECK: %[[EMPTY:.*]] = simulation.container.clone %[[A]]
// CHECK: simulation.container.delete %[[EMPTY]]
// CHECK: simulation.assoc.read %[[EMPTY]],
// CHECK: simulation.assoc.set_default %[[B]],
// CHECK: simulation.ref.store %[[B]]

// CHECK: simulation.container.export_fixed
// CHECK: %[[B:.*]] = simulation.assoc.create
// CHECK: simulation.assoc.set_default %[[B]],
// CHECK: simulation.aggregate.construct %[[B]]

// CHECK: %[[DYNAMIC:.*]] = simulation.container.create
// CHECK: %[[B:.*]] = simulation.assoc.create
// CHECK: simulation.assoc.set_default %[[B]],
// CHECK: simulation.container.write %[[DYNAMIC]], %{{.*}}, %[[B]]

// CHECK: %[[OUTER:.*]] = simulation.assoc.create
// CHECK-SAME: key_kind = #simulation.assoc_key_kind<signed>
// CHECK: %[[B:.*]] = simulation.assoc.create
// CHECK-SAME: key_kind = #simulation.assoc_key_kind<string>
// CHECK: simulation.assoc.set_default %[[B]],
// CHECK: simulation.assoc.write %[[OUTER]], %{{.*}}, %[[B]]
// CHECK: simulation.ref.store %[[OUTER]]

// CHECK: %[[OUTER:.*]] = simulation.assoc.create
// CHECK: simulation.assoc.write %[[OUTER]], %{{.*}}, %{{.*}} : (!simulation.assoc_array<!simulation.string, !simulation.queue<!simulation.packed_array<1 : 0 x !simulation.packed_array<3 : 0 x i1>>, 0>,
