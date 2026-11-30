// RUN: talos-opt %s '--lower-talos-to-sim=vpi=full' -o %t.mlir
// RUN: env TALOS_TEST_INPUT=%t.mlir %obj_root/test/talos-design-database-dump-test \
// RUN:   --gtest_filter=GeneratedDesignDatabase.BuiltinClassAliases

// Direct builtin declarations need canonical specialization inventory even
// when no user class extends a builtin. Typedefs remain separate declarations.
!word = !talos.integral<32, true, false, 31 : 0, int>
!mailbox = !talos.class_handle<@std::@mailbox>
!semaphore = !talos.class_handle<@std::@semaphore>
!process = !talos.class_handle<@std::@process>
module attributes {
  llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  talos.sv.symbol.definition @top <{
    definition_kind = 0 : i32, hierarchical_name = "top", name = "top",
    node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{
    hierarchical_name = "$root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @unit <{
      hierarchical_name = "$unit", node_id = 2 : i64}> {
      talos.sv.type.type_alias @word <{
        hierarchical_name = "$unit::Word", name = "Word", node_id = 19 : i64,
        semantic_type = !word
      }> attributes {
        vpi_typedef_layers = [{aliases = [@root::@unit::@word], path = array<i64>}]
      } {}
      talos.sv.type.type_alias @sem <{
        hierarchical_name = "$unit::Sem", name = "Sem", node_id = 3 : i64,
        semantic_type = !semaphore
      }> attributes {
        vpi_typedef_layers = [{aliases = [@root::@unit::@sem], path = array<i64>}]
      } {}
      talos.sv.type.type_alias @process <{
        hierarchical_name = "$unit::Process", name = "Process", node_id = 4 : i64,
        semantic_type = !process
      }> attributes {
        vpi_typedef_layers = [{aliases = [@root::@unit::@process], path = array<i64>}]
      } {}
      talos.sv.type.type_alias @mailbox <{
        hierarchical_name = "$unit::Mailbox", name = "Mailbox", node_id = 5 : i64,
        semantic_type = !mailbox
      }> attributes {
        vpi_typedef_layers = [{aliases = [@root::@unit::@mailbox], path = array<i64>}]
      } {}
    }
    talos.sv.symbol.instance @instance <{
      hierarchical_name = "top", is_uninstantiated = false, name = "top",
      node_id = 6 : i64, referenced_path = "top", referenced_symbol = @top}> {
      talos.sv.symbol.instance_body @body <{
        hierarchical_name = "top", name = "top", node_id = 7 : i64
      }> attributes {
        vpi_scope_kind = 32 : i32, simulation.vpi_top = true,
        simulation.vpi_definition_name = "top",
        time_unit_fs = 1000000 : i64, time_precision_fs = 1000000 : i64
      } {
        talos.sv.symbol.variable @sem <{
          hierarchical_name = "top.sem", name = "sem", node_id = 8 : i64,
          lifetime = 1 : i32, semantic_type = !semaphore}> {}
        talos.sv.symbol.variable @sem_alias <{
          hierarchical_name = "top.sem_alias", name = "sem_alias", node_id = 9 : i64,
          lifetime = 1 : i32, semantic_type = !semaphore
        }> attributes {
          vpi_typedef_layers = [{aliases = [@root::@unit::@sem], path = array<i64>}]
        } {}
        talos.sv.symbol.variable @process <{
          hierarchical_name = "top.process", name = "process", node_id = 10 : i64,
          lifetime = 1 : i32, semantic_type = !process}> {}
        talos.sv.symbol.variable @process_alias <{
          hierarchical_name = "top.process_alias", name = "process_alias", node_id = 11 : i64,
          lifetime = 1 : i32, semantic_type = !process
        }> attributes {
          vpi_typedef_layers = [{aliases = [@root::@unit::@process], path = array<i64>}]
        } {}
        talos.sv.symbol.variable @mailbox <{
          hierarchical_name = "top.mailbox", name = "mailbox", node_id = 12 : i64,
          lifetime = 1 : i32, semantic_type = !mailbox}> {}
        talos.sv.symbol.variable @mailbox_alias <{
          hierarchical_name = "top.mailbox_alias", name = "mailbox_alias", node_id = 13 : i64,
          lifetime = 1 : i32, semantic_type = !mailbox
        }> attributes {
          vpi_typedef_layers = [{aliases = [@root::@unit::@mailbox], path = array<i64>}]
        } {}
      }
    }
  }
  talos.sv.symbol.package @std <{
    hierarchical_name = "std", name = "std", node_id = 14 : i64}> {
    talos.sv.type.class_type @semaphore <{
      hierarchical_name = "std::semaphore", name = "semaphore", node_id = 15 : i64,
      semantic_type = !talos.class_handle<@std::@semaphore>,
      is_abstract = false, is_final = false, is_interface = false,
      is_uninstantiated = false, has_base_constructor_call = false,
      has_cycles = false, bitstream_width = 0 : i64,
      declared_interfaces = [], implemented_interfaces = [],
      generic_parameter_paths = [], generic_parameter_symbols = []}> {}
    talos.sv.type.class_type @process <{
      hierarchical_name = "std::process", name = "process", node_id = 16 : i64,
      semantic_type = !talos.class_handle<@std::@process>,
      is_abstract = true, is_final = true, is_interface = false,
      is_uninstantiated = false, has_base_constructor_call = false,
      has_cycles = false, bitstream_width = 0 : i64,
      declared_interfaces = [], implemented_interfaces = [],
      generic_parameter_paths = [], generic_parameter_symbols = []}> {}
    talos.sv.type.class_type @mailbox <{
      hierarchical_name = "std::mailbox#(int)", name = "mailbox", node_id = 17 : i64,
      semantic_type = !mailbox,
      is_abstract = false, is_final = false, is_interface = false,
      is_uninstantiated = false, has_base_constructor_call = false,
      has_cycles = false, bitstream_width = 0 : i64,
      declared_interfaces = [], implemented_interfaces = [],
      generic_parameter_paths = ["std::mailbox#(int)::T"],
      generic_parameter_symbols = [@std::@mailbox::@T]}> {
      talos.sv.symbol.type_parameter @T <{
        hierarchical_name = "std::mailbox#(int)::T", name = "T", node_id = 18 : i64,
        semantic_type = !word
      }> attributes {
        vpi_typedef_layers = [{aliases = [@root::@unit::@word], path = array<i64>}]
      } {}
    }
  }
}
