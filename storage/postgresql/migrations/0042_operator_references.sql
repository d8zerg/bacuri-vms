BEGIN;
-- Point configuration follows inventory identity and keeps the existing deletion cascades.
ALTER TABLE bacuri_maps.camera_neighbors SET SCHEMA bacuri_inventory;
ALTER TABLE bacuri_events.alert_policies SET SCHEMA bacuri_inventory;

-- Each handover refers to the durable site/actor identity already maintained by the event feed.
INSERT INTO bacuri_events.access_versions(user_id,site_id,revision)
    SELECT user_id,site_id,0 FROM bacuri_access.site_roles
    UNION SELECT sender_id,site_id,0 FROM bacuri_events.shift_handovers
    UNION SELECT recipient_id,site_id,0 FROM bacuri_events.shift_handovers WHERE recipient_id IS NOT NULL
    ON CONFLICT (user_id,site_id) DO NOTHING;
ALTER TABLE bacuri_events.shift_handovers
    ADD FOREIGN KEY(sender_id,site_id) REFERENCES bacuri_events.access_versions(user_id,site_id),
    ADD FOREIGN KEY(recipient_id,site_id) REFERENCES bacuri_events.access_versions(user_id,site_id),
    DROP CONSTRAINT shift_handovers_site_id_fkey,
    DROP CONSTRAINT shift_handovers_sender_id_fkey,
    DROP CONSTRAINT shift_handovers_recipient_id_fkey;
INSERT INTO bacuri_meta.schema_migrations VALUES (42);
COMMIT;
