-- Enforce one current Gemini session per device/provider and deduplicate identical memories.
-- Keep the most recently updated record before adding the unique indexes.
delete from public.conversation_sessions older
using public.conversation_sessions newer
where older.device_id = newer.device_id
  and older.provider = newer.provider
  and (older.updated_at, older.id) < (newer.updated_at, newer.id);

update public.conversation_sessions
set expires_at = updated_at + interval '2 hours 10 minutes'
where expires_at is null;

create unique index if not exists conversation_sessions_device_provider_unique
  on public.conversation_sessions (device_id, provider);

alter table public.memory_entries add column if not exists content_hash text;

update public.memory_entries
set content_hash = encode(digest(coalesce(content->>'text', content::text), 'sha256'), 'hex')
where content_hash is null;

delete from public.memory_entries older
using public.memory_entries newer
where older.device_id = newer.device_id
  and older.memory_type = newer.memory_type
  and older.content_hash = newer.content_hash
  and (older.updated_at, older.id) < (newer.updated_at, newer.id);

alter table public.memory_entries alter column content_hash set not null;

create unique index if not exists memory_entries_device_type_content_hash_unique
  on public.memory_entries (device_id, memory_type, content_hash);
