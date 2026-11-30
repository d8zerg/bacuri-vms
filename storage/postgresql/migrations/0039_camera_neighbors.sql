BEGIN;
CREATE TABLE bacuri_maps.camera_neighbors (
    site_id uuid NOT NULL,
    point_id uuid NOT NULL,
    direction text NOT NULL CHECK (direction IN ('up','right','down','left')),
    target_point_id uuid NOT NULL CHECK (target_point_id <> point_id),
    PRIMARY KEY (site_id,point_id,direction),
    FOREIGN KEY (site_id,point_id) REFERENCES bacuri_inventory.observation_points ON DELETE CASCADE,
    FOREIGN KEY (site_id,target_point_id) REFERENCES bacuri_inventory.observation_points ON DELETE CASCADE
);
CREATE INDEX camera_neighbors_target_idx ON bacuri_maps.camera_neighbors (site_id,target_point_id);
INSERT INTO bacuri_meta.schema_migrations VALUES (39);
COMMIT;
