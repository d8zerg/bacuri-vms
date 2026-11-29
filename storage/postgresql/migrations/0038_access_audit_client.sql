BEGIN;
ALTER TABLE bacuri_access.access_audit ADD COLUMN client text
    CHECK (client IN ('browser','desktop','console'));
ALTER TABLE bacuri_access.access_audit ALTER COLUMN client
    SET DEFAULT nullif(current_setting('bacuri.client',true),'');
INSERT INTO bacuri_meta.schema_migrations VALUES (38);
COMMIT;
