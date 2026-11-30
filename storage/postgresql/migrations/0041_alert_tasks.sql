BEGIN;
CREATE TABLE bacuri_events.alert_policies (
    site_id uuid NOT NULL,
    point_id uuid NOT NULL,
    priority text NOT NULL CHECK (priority IN ('normal','critical')),
    procedure text NOT NULL CHECK (length(procedure)<=2048),
    PRIMARY KEY(site_id,point_id),
    FOREIGN KEY(site_id,point_id) REFERENCES bacuri_inventory.observation_points ON DELETE CASCADE
);
ALTER TABLE bacuri_events.alerts
    ADD COLUMN priority text NOT NULL DEFAULT 'normal' CHECK (priority IN ('normal','critical')),
    ADD COLUMN procedure text NOT NULL DEFAULT '';
CREATE OR REPLACE VIEW bacuri_events.alert_details AS
SELECT a.site_id,a.position,a.alert_id,a.source_id,a.observation_id,a.point_id,
       o.binding_revision,o.type,o.observed_at_utc_us,o.time_basis,o.uncertainty_us,a.work_state,a.priority
FROM bacuri_events.alerts a JOIN bacuri_events.observations o USING(site_id,source_id,observation_id);
ALTER TABLE bacuri_events.alert_audit DROP CONSTRAINT alert_audit_action_check;
ALTER TABLE bacuri_events.alert_audit ADD CHECK(action IN
 ('transfer','defer','claim','record_result','close','delegate','revoke','export','camera_control','recording_policy','manual_recording','recording_storage','archive_hold','case_change','video_rule','node_acceleration','bookmark','shift_sent','shift_accepted'));
INSERT INTO bacuri_meta.schema_migrations VALUES (41);
COMMIT;
