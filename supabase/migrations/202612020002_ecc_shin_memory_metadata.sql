-- ECC Shin persistent memory metadata and session resumption support.
-- Applied after 202612020001_ecc_shin_core.sql.
alter table public.memory_entries
  add column if not exists title text,
  add column if not exists memory_key text,
  add column if not exists source text not null default 'conversation'
    check (source in ('user', 'conversation', 'project', 'system')),
  add column if not exists confidence real not null default 1
    check (confidence >= 0 and confidence <= 1),
  add column if not exists metadata jsonb not null default '{}'::jsonb,
  add column if not exists expires_at timestamptz,
  add column if not exists last_accessed_at timestamptz;

create index if not exists memory_entries_device_importance_updated_idx
  on public.memory_entries (device_id, importance desc, updated_at desc);
create index if not exists memory_entries_device_expiry_idx
  on public.memory_entries (device_id, expires_at)
  where expires_at is not null;

alter table public.conversation_sessions
  add column if not exists summary text,
  add column if not exists metadata jsonb not null default '{}'::jsonb;
