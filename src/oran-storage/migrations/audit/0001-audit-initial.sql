-- audit.db v1 schema: permission audit decisions and redacted turn traces.

CREATE TABLE IF NOT EXISTS audit_events(
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  event_kind TEXT NOT NULL DEFAULT 'permission_decision',
  scope_key TEXT NOT NULL,
  agent_key TEXT NOT NULL,
  tool_name TEXT NOT NULL,
  identity TEXT NOT NULL,
  verdict TEXT NOT NULL,
  outcome TEXT NOT NULL,
  reason TEXT NOT NULL,
  input_hash_hex TEXT,
  parent_turn_id BLOB NULL,
  metadata_json TEXT NOT NULL DEFAULT '{}',
  created_at TEXT NOT NULL
);

CREATE INDEX IF NOT EXISTS idx_audit_events_scope_created
  ON audit_events(scope_key, created_at DESC, id DESC);

CREATE INDEX IF NOT EXISTS idx_audit_events_agent_created
  ON audit_events(agent_key, created_at DESC, id DESC);

CREATE INDEX IF NOT EXISTS idx_audit_events_outcome
  ON audit_events(outcome, created_at DESC);

CREATE INDEX IF NOT EXISTS idx_audit_events_parent_turn
  ON audit_events(parent_turn_id, id ASC)
  WHERE parent_turn_id IS NOT NULL;

CREATE TABLE IF NOT EXISTS trace_turns(
  turn_id BLOB PRIMARY KEY CHECK(length(turn_id) = 16),
  parent_turn_id BLOB CHECK(parent_turn_id IS NULL OR length(parent_turn_id) = 16),
  session_id BLOB NOT NULL CHECK(length(session_id) = 16),
  agent_key TEXT NOT NULL,
  origin TEXT NOT NULL,
  route_profile TEXT NOT NULL,
  route_model TEXT NOT NULL,
  started_at_ns INTEGER NOT NULL,
  finished_at_ns INTEGER NOT NULL,
  stop_reason TEXT NOT NULL,
  iteration_count INTEGER NOT NULL,
  prompt_prefix_hash INTEGER NOT NULL,
  prompt_prefix_bytes INTEGER NOT NULL,
  active_catalog_hash INTEGER NOT NULL,
  cache_creation_tokens INTEGER NOT NULL DEFAULT 0,
  cache_read_tokens INTEGER NOT NULL DEFAULT 0,
  input_tokens INTEGER NOT NULL DEFAULT 0,
  output_tokens INTEGER NOT NULL DEFAULT 0,
  cost_estimate_usd REAL NOT NULL DEFAULT 0,
  cancellation_phase TEXT,
  context_json BLOB NOT NULL DEFAULT X'7b7d',
  schema_version INTEGER NOT NULL DEFAULT 1
);

CREATE INDEX IF NOT EXISTS idx_trace_session
  ON trace_turns(session_id, started_at_ns);

CREATE INDEX IF NOT EXISTS idx_trace_agent
  ON trace_turns(agent_key, started_at_ns);
