INSERT INTO bacuri_access.local_users(username,password_hash) VALUES ('grant-migration','unused');
INSERT INTO bacuri_access.browser_sessions(token_hash,user_id,expires_at,login_method,oidc_site,oidc_until,sealed_refresh_token)
SELECT 'existing-provider-session',user_id,now()+interval '1 hour','oidc','10000000-0000-4000-8000-000000000001',
       now()+interval '40 seconds','existing-ciphertext'
FROM bacuri_access.local_users WHERE username='grant-migration';
CREATE TEMP TABLE expected_provider_grant AS
    SELECT token_hash,oidc_site,oidc_until,sealed_refresh_token FROM bacuri_access.browser_sessions
    WHERE token_hash='existing-provider-session';
\ir ../../storage/postgresql/migrations/0037_shared_oidc_grants.sql
DO $$
BEGIN
    ASSERT EXISTS (SELECT FROM expected_provider_grant e JOIN bacuri_access.oidc_grants g
                   ON (g.grant_hash,g.site_id,g.valid_until,g.sealed_refresh_token)=
                      (e.token_hash,e.oidc_site,e.oidc_until,e.sealed_refresh_token)
                   JOIN bacuri_access.browser_sessions b ON b.oidc_grant_hash=g.grant_hash AND b.token_hash=e.token_hash);
    DELETE FROM bacuri_access.oidc_grants WHERE grant_hash='existing-provider-session';
    ASSERT NOT EXISTS (SELECT FROM bacuri_access.browser_sessions WHERE token_hash='existing-provider-session');
END $$;
DELETE FROM bacuri_access.local_users WHERE username='grant-migration';
