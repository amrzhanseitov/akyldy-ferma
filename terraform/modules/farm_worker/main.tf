resource "cloudflare_workers_kv_namespace" "state" {
  count      = var.kv_binding == null ? 0 : 1
  account_id = var.account_id
  title      = "${var.script_name}-state"
}

locals {
  # All bindings share one shape so the list has a single element type.
  secret_bindings = [for name, value in var.secrets : { name = name, type = "secret_text", text = value, namespace_id = null }]
  plain_bindings  = [for name, value in var.vars : { name = name, type = "plain_text", text = value, namespace_id = null }]
  kv_bindings     = var.kv_binding == null ? [] : [{ name = var.kv_binding, type = "kv_namespace", text = null, namespace_id = cloudflare_workers_kv_namespace.state[0].id }]
  ai_bindings     = var.ai_binding == null ? [] : [{ name = var.ai_binding, type = "ai", text = null, namespace_id = null }]
}

resource "cloudflare_workers_script" "farm" {
  account_id         = var.account_id
  script_name        = var.script_name
  content_file       = var.script_file
  content_sha256     = filesha256(var.script_file)
  main_module        = var.main_module
  compatibility_date = var.compatibility_date
  bindings           = concat(local.secret_bindings, local.plain_bindings, local.kv_bindings, local.ai_bindings)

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
