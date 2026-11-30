locals {
  # All bindings share one shape so the list has a single element type.
  secret_bindings = [for name, value in var.secrets : { name = name, type = "secret_text", text = value, class_name = null }]
  plain_bindings  = [for name, value in var.vars : { name = name, type = "plain_text", text = value, class_name = null }]
  ai_bindings     = var.ai_binding == null ? [] : [{ name = var.ai_binding, type = "ai", text = null, class_name = null }]
  do_bindings     = var.durable_object == null ? [] : [{ name = var.durable_object.binding, type = "durable_object_namespace", text = null, class_name = var.durable_object.class_name }]
  do_migration    = var.durable_object == null ? false : var.durable_object.migrate
}

resource "cloudflare_workers_script" "farm" {
  account_id         = var.account_id
  script_name        = var.script_name
  content_file       = var.script_file
  content_sha256     = filesha256(var.script_file)
  main_module        = var.main_module
  compatibility_date = var.compatibility_date
  bindings           = concat(local.secret_bindings, local.plain_bindings, local.ai_bindings, local.do_bindings)

  # First deploy creates the Durable Object class with SQLite storage.
  migrations = local.do_migration ? {
    new_tag            = "v1"
    new_sqlite_classes = [var.durable_object.class_name]
  } : null

  # Workers Logs: requests and errors are visible in the dashboard.
  observability = {
    enabled = true
  }
}

resource "cloudflare_workers_script_subdomain" "farm" {
  account_id  = var.account_id
  script_name = cloudflare_workers_script.farm.script_name
  enabled     = true
}

resource "cloudflare_workers_cron_trigger" "report" {
  count       = var.report_cron == null ? 0 : 1
  account_id  = var.account_id
  script_name = cloudflare_workers_script.farm.script_name
  schedules   = [{ cron = var.report_cron }]
}
