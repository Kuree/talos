// RUN: env TALOS_TEST_INPUT=%s %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.UnnamedBlockItems

// IEEE 1800-2023 9.3.4: the items of an unnamed block cannot be referenced
// hierarchically. top.x of the unnamed begin and top.y of the unnamed fork are
// reached only through their blocks; the module variable top.x and the named
// block item top.nb.w keep their names.
#word = #simulation.vpi_type<kind = int, isSigned = true, isFourState = false, range = [31, 0], children = [], childNames = []>
module attributes {llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8", llvm.target_triple = "x86_64-unknown-linux-gnu"} {
  simulation.design @unnamed_block_items attributes {simulation.display_paths = {"top.x.$shadow.0" = "top.x"}} {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.storage.decl 0 in 1 : i32 static hierarchy "top.x" debug "x" <{vpi_type = #word}>
    simulation.storage.decl 1 in 1 : i32 static hierarchy "top.x.$shadow.0" debug "x" <{vpi_type = #word}>
    simulation.storage.decl 2 in 1 : i32 static hierarchy "top.y" debug "y" <{vpi_type = #word}>
    simulation.storage.decl 3 in 1 : i32 static hierarchy "top.nb.w" debug "w" <{vpi_type = #word}>
    simulation.code_unit.decl 1 in 1 initial hierarchy "top.first"
    simulation.code_unit.decl 2 in 1 initial hierarchy "top.second"
    simulation.code_unit.decl 3 in 1 initial hierarchy "top.third"
    simulation.statement.decl 11 in 1 scope 1 type 4 <{is_scope}>
    simulation.statement_site.decl 110 on 11 phase 0
    simulation.vpi_statement_relation.decl code_unit 1 type 24 selector 104 ordinal 0 modes 1 to 11
    simulation.vpi_static_local.bind 1 in 1 within 11 ordinal 0
    simulation.statement.decl 12 in 2 scope 1 type 18 <{is_scope}>
    simulation.statement_site.decl 120 on 12 phase 0
    simulation.vpi_statement_relation.decl code_unit 2 type 24 selector 104 ordinal 0 modes 1 to 12
    simulation.vpi_static_local.bind 2 in 2 within 12 ordinal 0
    simulation.statement.decl 13 in 3 scope 1 type 33 name "nb" <{is_scope}>
    simulation.statement_site.decl 130 on 13 phase 0
    simulation.vpi_statement_relation.decl code_unit 3 type 24 selector 104 ordinal 0 modes 1 to 13
    simulation.vpi_static_local.bind 3 in 3 within 13 ordinal 0
    simulation.func @first(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 1 : i64}> {
      simulation.return
    }
    simulation.func @second(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      simulation.return
    }
    simulation.func @third(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      simulation.return
    }
  }
}
