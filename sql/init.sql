-- Short URL Service database initialization script.
-- Usage:
--   mysql -u root -p < sql/init.sql

CREATE DATABASE IF NOT EXISTS short_url_db
    DEFAULT CHARACTER SET utf8mb4
    DEFAULT COLLATE utf8mb4_unicode_ci;

USE short_url_db;

CREATE TABLE IF NOT EXISTS url_mapping (
    id BIGINT UNSIGNED NOT NULL AUTO_INCREMENT COMMENT 'Auto-increment primary key used to generate Base62 short code',
    short_code VARCHAR(10) NULL COMMENT 'Base62 short code',
    long_url TEXT NOT NULL COMMENT 'Original long URL',
    create_time TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP COMMENT 'Creation time',
    PRIMARY KEY (id),
    UNIQUE KEY uk_short_code (short_code)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;