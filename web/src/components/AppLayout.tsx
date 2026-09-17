import { useMutation, useQueryClient } from "@tanstack/react-query";
import { Bell, Check, ChevronsUpDown, KeyRound, LogOut, Plus, Radio, Search, Star } from "lucide-react";
import { useState, type FormEvent } from "react";
import { NavLink, Outlet, useNavigate } from "react-router-dom";

import { Button } from "@/components/ui/button";
import { Dialog, DialogContent, DialogFooter, DialogHeader, DialogTitle } from "@/components/ui/dialog";
import {
  DropdownMenu,
  DropdownMenuContent,
  DropdownMenuItem,
  DropdownMenuLabel,
  DropdownMenuSeparator,
  DropdownMenuTrigger,
} from "@/components/ui/dropdown-menu";
import { Input } from "@/components/ui/input";
import { Label } from "@/components/ui/label";
import { ErrorState } from "@/components/states";
import { api } from "@/lib/api";
import { useAuth } from "@/lib/auth";
import { useProjectId, useProjects } from "@/lib/hooks";
import type { Project } from "@/lib/types";
import { cn } from "@/lib/utils";

const NAV = [
  { to: "search", label: "Search", icon: Search },
  { to: "tail", label: "Live tail", icon: Radio },
  { to: "saved", label: "Saved queries", icon: Star },
  { to: "alerts", label: "Alerts", icon: Bell },
  { to: "ingest", label: "Ingestion", icon: KeyRound },
];

function Logo() {
  return (
    <div className="flex items-center gap-2 font-semibold tracking-tight">
      <img src="/favicon.svg" alt="" className="h-6 w-6" />
      LogLens
    </div>
  );
}

function ProjectSwitcher() {
  const projectId = useProjectId();
  const { data: projects = [] } = useProjects();
  const navigate = useNavigate();
  const [creating, setCreating] = useState(false);
  const current = projects.find((p) => p.id === projectId);
  return (
    <>
      <DropdownMenu>
        <DropdownMenuTrigger asChild>
          <Button variant="outline" className="w-full justify-between md:w-56" aria-label="Switch project">
            <span className="truncate">{current?.name ?? "Select project"}</span>
            <ChevronsUpDown className="opacity-60" />
          </Button>
        </DropdownMenuTrigger>
        <DropdownMenuContent align="start" className="w-56">
          <DropdownMenuLabel>Projects</DropdownMenuLabel>
          {projects.map((p) => (
            <DropdownMenuItem key={p.id} onSelect={() => navigate(`/p/${p.id}/search`)}>
              <Check className={cn(p.id === projectId ? "opacity-100" : "opacity-0")} />
              <span className="truncate">{p.name}</span>
            </DropdownMenuItem>
          ))}
          <DropdownMenuSeparator />
          <DropdownMenuItem onSelect={() => setCreating(true)}>
            <Plus /> New project
          </DropdownMenuItem>
        </DropdownMenuContent>
      </DropdownMenu>
      <CreateProjectDialog open={creating} onOpenChange={setCreating} />
    </>
  );
}

function CreateProjectDialog({ open, onOpenChange }: { open: boolean; onOpenChange(o: boolean): void }) {
  const [name, setName] = useState("");
  const qc = useQueryClient();
  const navigate = useNavigate();
  const create = useMutation({
    mutationFn: (n: string) => api<{ project: Project }>("/projects", { method: "POST", json: { name: n } }),
    onSuccess: ({ project }) => {
      qc.invalidateQueries({ queryKey: ["projects"] });
      onOpenChange(false);
      setName("");
      navigate(`/p/${project.id}/ingest`);
    },
  });
  const submit = (e: FormEvent) => {
    e.preventDefault();
    create.mutate(name);
  };
  return (
    <Dialog open={open} onOpenChange={onOpenChange}>
      <DialogContent>
        <form onSubmit={submit} className="grid gap-4">
          <DialogHeader>
            <DialogTitle>New project</DialogTitle>
          </DialogHeader>
          <div className="grid gap-2">
            <Label htmlFor="project-name">Name</Label>
            <Input id="project-name" value={name} onChange={(e) => setName(e.target.value)} autoFocus required maxLength={100} />
          </div>
          {create.error && <ErrorState error={create.error} />}
          <DialogFooter>
            <Button type="submit" disabled={create.isPending || !name.trim()}>
              {create.isPending ? "Creating…" : "Create project"}
            </Button>
          </DialogFooter>
        </form>
      </DialogContent>
    </Dialog>
  );
}

function UserMenu() {
  const { user, logout } = useAuth();
  const initials = (user?.name || user?.email || "?").slice(0, 1).toUpperCase();
  return (
    <DropdownMenu>
      <DropdownMenuTrigger asChild>
        <Button variant="ghost" size="icon" className="rounded-full" aria-label="Account">
          <span className="flex h-8 w-8 items-center justify-center rounded-full bg-primary/20 text-sm font-semibold text-primary">
            {initials}
          </span>
        </Button>
      </DropdownMenuTrigger>
      <DropdownMenuContent align="end">
        <DropdownMenuLabel className="truncate">{user?.email}</DropdownMenuLabel>
        <DropdownMenuSeparator />
        <DropdownMenuItem onSelect={logout}>
          <LogOut /> Sign out
        </DropdownMenuItem>
      </DropdownMenuContent>
    </DropdownMenu>
  );
}

export function AppLayout() {
  const { error, refetch } = useProjects();
  return (
    <div className="flex min-h-full flex-col md:flex-row">
      <aside className="border-b bg-card/40 md:sticky md:top-0 md:h-screen md:w-60 md:shrink-0 md:border-b-0 md:border-r">
        <div className="flex h-14 items-center justify-between px-4 md:px-5">
          <Logo />
          <div className="md:hidden">
            <UserMenu />
          </div>
        </div>
        <nav className="flex gap-1 overflow-x-auto px-2 pb-2 md:flex-col md:px-3" aria-label="Main">
          {NAV.map(({ to, label, icon: Icon }) => (
            <NavLink
              key={to}
              to={to}
              className={({ isActive }) =>
                cn(
                  "flex shrink-0 items-center gap-2.5 rounded-md px-3 py-2 text-sm text-muted-foreground transition-colors hover:bg-accent hover:text-foreground",
                  isActive && "bg-accent font-medium text-foreground",
                )
              }
            >
              <Icon className="h-4 w-4" />
              {label}
            </NavLink>
          ))}
        </nav>
      </aside>
      <div className="flex min-w-0 flex-1 flex-col">
        <header className="sticky top-0 z-30 flex h-14 items-center gap-3 border-b bg-background/85 px-4 backdrop-blur md:px-6">
          <ProjectSwitcher />
          <div className="ml-auto hidden md:block">
            <UserMenu />
          </div>
        </header>
        <main className="mx-auto w-full max-w-7xl flex-1 space-y-6 p-4 md:p-6">
          {error ? <ErrorState error={error} onRetry={() => refetch()} /> : <Outlet />}
        </main>
      </div>
    </div>
  );
}
