CREATE TABLE IF NOT EXISTS events (
 id TEXT PRIMARY KEY,
 day TEXT NOT NULL,
 event TEXT NOT NULL CHECK(event IN ('page_view','download','attempt','verified','failed')),
 platform TEXT NOT NULL CHECK(platform IN ('desktop','mobile')),
 version TEXT NOT NULL,
 mode TEXT NOT NULL CHECK(mode IN ('none','keep','full','clean'))
);
CREATE INDEX IF NOT EXISTS events_day ON events(day);
