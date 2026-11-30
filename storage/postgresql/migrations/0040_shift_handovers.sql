BEGIN;
CREATE TABLE bacuri_events.shift_handovers (
    site_id uuid NOT NULL REFERENCES bacuri_inventory.sites,
    station_id uuid NOT NULL,
    id uuid NOT NULL,
    sender_id uuid NOT NULL REFERENCES bacuri_access.local_users,
    since_at timestamptz NOT NULL,
    sent_at timestamptz NOT NULL DEFAULT clock_timestamp(),
    note text NOT NULL,
    summary jsonb NOT NULL,
    recipient_id uuid REFERENCES bacuri_access.local_users,
    accepted_at timestamptz,
    PRIMARY KEY(site_id,id),
    CHECK ((recipient_id IS NULL) = (accepted_at IS NULL)),
    CHECK (recipient_id <> sender_id)
);
CREATE UNIQUE INDEX shift_pending ON bacuri_events.shift_handovers(site_id,station_id) WHERE accepted_at IS NULL;
CREATE INDEX shift_station_history ON bacuri_events.shift_handovers(site_id,station_id,sent_at DESC);
ALTER TABLE bacuri_events.alert_audit DROP CONSTRAINT alert_audit_action_check;
ALTER TABLE bacuri_events.alert_audit ADD CHECK(action IN
 ('claim','record_result','close','delegate','revoke','export','camera_control','recording_policy','manual_recording','recording_storage','archive_hold','case_change','video_rule','node_acceleration','bookmark','shift_sent','shift_accepted'));
INSERT INTO bacuri_meta.schema_migrations VALUES (40);
COMMIT;
