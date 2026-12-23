CREATE TABLE IF NOT EXISTS events (
 id TEXT PRIMARY KEY,
 day TEXT NOT NULL,
 event TEXT NOT NULL CHECK(event IN ('page_view','download','attempt','verified','failed')),
 platform TEXT NOT NULL CHECK(platform IN ('desktop','mobile')),
 version TEXT NOT NULL,
 mode TEXT NOT NULL CHECK(mode IN ('none','keep','full','clean'))
);
CREATE INDEX IF NOT EXISTS events_day ON events(day);

-- Additive migration; preserve the original UTC table.
CREATE TABLE IF NOT EXISTS events_v2 (
 id TEXT PRIMARY KEY, day TEXT NOT NULL,
 event TEXT NOT NULL CHECK(event IN ('page_view','download','attempt','verified','failed')),
 platform TEXT NOT NULL CHECK(platform IN ('desktop','mobile')),
 version TEXT NOT NULL,
 mode TEXT NOT NULL CHECK(mode IN ('none','keep','full','clean')),
 operation_id TEXT,
 source TEXT NOT NULL CHECK(source IN ('none','cache','release'))
);
CREATE INDEX IF NOT EXISTS events_v2_day ON events_v2(day);
CREATE UNIQUE INDEX IF NOT EXISTS events_v2_attempt ON events_v2(operation_id) WHERE event='attempt';
CREATE UNIQUE INDEX IF NOT EXISTS events_v2_outcome ON events_v2(operation_id) WHERE event IN ('verified','failed');
