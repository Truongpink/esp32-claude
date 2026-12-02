-- ECC Shin memory tools and session lifecycle.
-- Device access remains exclusively server-side through service_role.
alter table public.tool_audit_logs drop constraint if exists tool_audit_logs_tool_name_check;
alter table public.tool_audit_logs add constraint tool_audit_logs_tool_name_check
  check (tool_name in ('web_search', 'gold_price', 'fuel_price', 'memory_read', 'memory_save'));

create index if not exists memory_entries_device_importance_updated_idx
  on public.memory_entries (device_id, importance desc, updated_at desc);
