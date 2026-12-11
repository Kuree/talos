// RUN: talos-opt %s --split-input-file --verify-diagnostics -o /dev/null

// Design-level operations sit directly in a module or a design, so a search
// for them never steps into function bodies.

module {
  func.func @holder() {
    // expected-error@+1 {{'simulation.design' op expects parent op 'builtin.module' or 'simulation.design'}}
    simulation.design @nested {
    }
    func.return
  }
}

// -----

module {
  simulation.design @top {
    simulation.scope.decl 0
    simulation.func @body(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 12 : i32}> {
      // expected-error@+1 {{'simulation.storage.decl' op expects parent op 'builtin.module' or 'simulation.design'}}
      simulation.storage.decl 0 in 0 : i8 design
      simulation.return
    }
  }
}

// -----

module {
  func.func @holder() {
    // expected-error@+1 {{'simulation.func' op expects parent op 'builtin.module' or 'simulation.design'}}
    simulation.func @nested(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 12 : i32}> {
      simulation.return
    }
    func.return
  }
}
