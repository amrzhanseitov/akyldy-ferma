# Stops prod values from being applied into the dev state and the other way round.
resource "terraform_data" "workspace_guard" {
  lifecycle {
    precondition {
      condition     = terraform.workspace == var.env
      error_message = "Workspace and env differ. Run: terraform workspace select ${var.env}"
    }
  }
}

module "farm" {
  source = "./modules/farm_worker"

  account_id        = var.account_id
  workers_subdomain = var.workers_subdomain
  script_name       = var.env == "prod" ? var.name : "${var.name}-${var.env}"
  script_file       = "${path.root}/${var.script_file}"
  secrets           = var.secrets
  vars              = var.vars
  durable_object    = var.durable_object
  ai_binding        = var.ai_binding
  report_cron       = var.report_cron

  depends_on = [terraform_data.workspace_guard]
}
