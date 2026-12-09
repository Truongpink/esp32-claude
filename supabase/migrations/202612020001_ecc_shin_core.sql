-- ECC Shin foundation: device auth, future session/memory storage, and tool audit.
-- RLS is enabled; only the server-side service role is granted access.
create extension if not exists pgcrypto;

create table if not exists public.devices (
  device_id text primary key,
  credential_hash text not null check (credential_hash ~ '^[a-fA-F0-9]{64}$'),
  is_active boolean not null default true,
  created_at timestamptz not null default now(),
  updated_at timestamptz not null default now()
);

create table if not exists public.conversation_sessions (
  id uuid primary key default gen_random_uuid(),
  device_id text not null references public.devices(device_id) on delete cascade,
  provider text not null default 'gemini_live',
  session_handle text not null,
  expires_at timestamptz,
  created_at timestamptz not null default now(),
  updated_at timestamptz not null default now(),
  unique (device_id, provider, session_handle)
);
create index if not exists conversation_sessions_device_updated_idx
  on public.conversation_sessions (device_id, updated_at desc);

create table if not exists public.memory_entries (
  id uuid primary key default gen_random_uuid(),
  device_id text not null references public.devices(device_id) on delete cascade,
  memory_type text not null check (memory_type in ('session', 'long_term', 'user_preferences', 'project_knowledge')),
  content jsonb not null,
  importance smallint not null default 0 check (importance between 0 and 100),
  created_at timestamptz not null default now(),
  updated_at timestamptz not null default now()
);
create index if not exists memory_entries_device_type_updated_idx
  on public.memory_entries (device_id, memory_type, updated_at desc);

create table if not exists public.tool_audit_logs (
  id uuid primary key default gen_random_uuid(),
  device_id text not null references public.devices(device_id) on delete cascade,
  tool_name text not null check (tool_name in ('web_search', 'gold_price', 'fuel_price')),
  status text not null check (status in ('success', 'error')),
  request_id uuid not null,
  created_at timestamptz not null default now()
);
create index if not exists tool_audit_logs_device_created_idx
  on public.tool_audit_logs (device_id, created_at desc);

alter table public.devices enable row level security;
alter table public.conversation_sessions enable row level security;
alter table public.memory_entries enable row level security;
alter table public.tool_audit_logs enable row level security;

revoke all on public.devices, public.conversation_sessions, public.memory_entries, public.tool_audit_logs from anon, authenticated;
grant all on public.devices, public.conversation_sessions, public.memory_entries, public.tool_audit_logs to service_role;
