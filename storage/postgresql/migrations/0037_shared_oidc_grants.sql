BEGIN;
CREATE TABLE bacuri_access.oidc_grants (
    grant_hash text PRIMARY KEY,
    site_id uuid NOT NULL,
    valid_until timestamptz NOT NULL,
    sealed_refresh_token text NOT NULL
);
CREATE INDEX oidc_grant_refresh ON bacuri_access.oidc_grants(site_id,valid_until);
INSERT INTO bacuri_access.oidc_grants
    SELECT token_hash,oidc_site,oidc_until,sealed_refresh_token
    FROM bacuri_access.browser_sessions WHERE login_method='oidc';
ALTER TABLE bacuri_access.browser_sessions ADD COLUMN oidc_grant_hash text
    REFERENCES bacuri_access.oidc_grants(grant_hash) ON DELETE CASCADE;
UPDATE bacuri_access.browser_sessions SET oidc_grant_hash=token_hash WHERE login_method='oidc';
ALTER TABLE bacuri_access.browser_sessions DROP COLUMN oidc_until, DROP COLUMN sealed_refresh_token,
    ADD CHECK ((login_method='oidc') = (oidc_grant_hash IS NOT NULL));
CREATE INDEX sessions_by_oidc_grant ON bacuri_access.browser_sessions(oidc_grant_hash)
    WHERE oidc_grant_hash IS NOT NULL;
INSERT INTO bacuri_meta.schema_migrations VALUES (37);
COMMIT;
