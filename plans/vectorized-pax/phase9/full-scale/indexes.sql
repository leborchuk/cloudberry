CREATE INDEX IF NOT EXISTS hits_idx
ON hits_pax USING btree (CounterID, EventDate, UserID, EventTime, WatchID);
CREATE INDEX IF NOT EXISTS cb_eventtime_searchphrase_idx
ON hits_pax (EventTime, SearchPhrase);
CREATE INDEX IF NOT EXISTS cb_searchphrase_idx
ON hits_pax (SearchPhrase);
CREATE INDEX IF NOT EXISTS cb_nonempty_eventtime_searchphrase_idx
ON hits_pax (EventTime, SearchPhrase) WHERE SearchPhrase <> '';
CREATE INDEX IF NOT EXISTS cb_nonempty_searchphrase_idx
ON hits_pax (SearchPhrase) WHERE SearchPhrase <> '';
ANALYZE hits_pax;
