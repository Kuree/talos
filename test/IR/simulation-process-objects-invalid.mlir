// RUN: talos-opt %s -talos-sim-private-argument-copies --split-input-file --verify-diagnostics

module {
  func.func @outside_sim_func(%process: !simulation.process) {
    // expected-error @below {{'simulation.process.control' op must be nested in simulation.func}}
    simulation.process.control kill %process to ^continued
  ^continued:
    func.return
  }
}

// -----

module {
  // expected-error @below {{'simulation.process.current' op must be nested in simulation.func}}
  %current = simulation.process.current
}

// -----

module {
  %null = simulation.process.null
  // expected-error @below {{'simulation.process.status' op must be nested in simulation.func}}
  %status = simulation.process.status %null
}

// -----

module {
  %null = simulation.process.null
  // expected-error @below {{'simulation.process.event_pending' op must be nested in simulation.func}}
  %pending = simulation.process.event_pending %null
}

// -----

module {
  %null = simulation.process.null
  // expected-error @below {{'simulation.process.random_state' op must be nested in simulation.func}}
  %state, %increment = simulation.process.random_state %null
}

// -----

module {
  %site = arith.constant 1 : i64
  // expected-error @below {{'simulation.monitor.read' op only a process has a random state}}
  simulation.monitor.read random %site : i64
}

// -----

module {
  %null = simulation.process.null
  // expected-error @below {{'simulation.monitor.read' op source must be a variable, net, or sampled site ID}}
  simulation.monitor.read sampled %null : !simulation.process
}

// -----

module {
  %ring = arith.constant 3 : i32
  // expected-error @below {{'simulation.monitor.read' op a sample ring has a 64-bit ID}}
  simulation.monitor.read past %ring : i32
}

// -----

module {
  simulation.design @observer_control {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 observer hierarchy "top.observer"
    simulation.func @observer(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i1
        <{entry_kind = 14 : i32, code_unit_id = 1 : i64}> {
      %current = simulation.process.current
      // expected-error @below {{'simulation.process.control' op is not permitted in an observer entry}}
      simulation.process.control suspend %current to ^continued
    ^continued:
      %false = arith.constant false
      simulation.return %false : i1
    }
  }
}

// -----

module {
  simulation.design @postponed_control {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 task hierarchy "top.postponed"
    simulation.func @postponed(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 12 : i32, home_region = 16 : i32,
                    code_unit_id = 1 : i64}> {
      %current = simulation.process.current
      // expected-error @below {{controls a process during $strobe}}
      simulation.process.control resume %current to ^continued
    ^continued:
      simulation.return
    }
  }
}

// -----

module {
  simulation.design @bad_process_continuation {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.bad"
    simulation.func @bad(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 1 : i64}> {
      %current = simulation.process.current
      %value = arith.constant 1 : i32
      // expected-error @below {{type mismatch for bb argument #0 of successor #0}}
      simulation.process.control suspend %current to ^continued(%value : i32)
    ^continued(%forwarded: i64):
      simulation.return
    }
  }
}

// -----

module {
  simulation.design @postponed_process_random_write {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 task hierarchy "top.postponed_rng"
    simulation.func @postponed(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 12 : i32, home_region = 16 : i32,
                    code_unit_id = 1 : i64}> {
      %current = simulation.process.current
      %seed = arith.constant 1 : i64
      // expected-error @below {{changes the state of a random number generator during $strobe}}
      simulation.process.set_random_state %current, %seed, %seed
      simulation.return
    }
  }
}

// -----

module {
  %ring = arith.constant 3 : i64
  // expected-error @below {{'simulation.monitor.read' op only a variable is read one time step later}}
  simulation.monitor.read delayed %ring : i64
}

// -----

module {
  %process = arith.constant 3 : i64
  // expected-error @below {{'simulation.monitor.read' op only a sample of a ring has an age}}
  simulation.monitor.read sampled %process : i64 age 1
}
