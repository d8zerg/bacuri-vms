CREATE TEMP TABLE operator_fixture AS
SELECT s.site_id,gen_random_uuid() AS source,gen_random_uuid() AS target,gen_random_uuid() AS handover,
       u.user_id AS sender,gen_random_uuid() AS recipient
FROM bacuri_inventory.sites s CROSS JOIN bacuri_access.local_users u
WHERE s.site_id='10000000-0000-4000-8000-000000000001' AND u.username='migration-operator';
INSERT INTO bacuri_inventory.observation_points(site_id,point_id,name)
    SELECT site_id,source,'Source' FROM operator_fixture UNION ALL SELECT site_id,target,'Target' FROM operator_fixture;
INSERT INTO bacuri_maps.camera_neighbors
    SELECT site_id,source,'left',target FROM operator_fixture UNION ALL SELECT site_id,target,'right',source FROM operator_fixture;
INSERT INTO bacuri_events.alert_policies SELECT site_id,source,'critical','Check passage' FROM operator_fixture;
INSERT INTO bacuri_access.local_users(user_id,username,password_hash) SELECT recipient,'migration-handover','unused' FROM operator_fixture;
INSERT INTO bacuri_events.shift_handovers(site_id,station_id,id,sender_id,recipient_id,since_at,accepted_at,note,summary)
    SELECT site_id,gen_random_uuid(),handover,sender,recipient,now(),now(),'Handover','{}' FROM operator_fixture;

\ir ../../storage/postgresql/migrations/0042_operator_references.sql

DO $$
DECLARE
    f operator_fixture%ROWTYPE;
BEGIN
    SELECT * INTO STRICT f FROM operator_fixture;
    ASSERT (SELECT count(*) FROM bacuri_inventory.camera_neighbors WHERE site_id=f.site_id AND point_id IN (f.source,f.target))=2;
    ASSERT EXISTS (SELECT FROM bacuri_inventory.alert_policies WHERE site_id=f.site_id AND point_id=f.source AND procedure='Check passage');
    ASSERT EXISTS (SELECT FROM bacuri_events.shift_handovers WHERE id=f.handover AND sender_id=f.sender AND recipient_id=f.recipient);
    ASSERT EXISTS (SELECT FROM bacuri_events.access_versions WHERE site_id=f.site_id AND user_id=f.recipient);
    BEGIN
        UPDATE bacuri_events.shift_handovers SET sender_id=gen_random_uuid() WHERE id=f.handover;
        RAISE EXCEPTION 'Accepted an unknown handover actor';
    EXCEPTION WHEN foreign_key_violation THEN NULL;
    END;
    DELETE FROM bacuri_inventory.observation_points WHERE site_id=f.site_id AND point_id=f.target;
    ASSERT NOT EXISTS (SELECT FROM bacuri_inventory.camera_neighbors WHERE site_id=f.site_id AND point_id IN (f.source,f.target));
    DELETE FROM bacuri_inventory.observation_points WHERE site_id=f.site_id AND point_id=f.source;
    ASSERT NOT EXISTS (SELECT FROM bacuri_inventory.alert_policies WHERE site_id=f.site_id AND point_id=f.source);
END $$;
