import { useQuery } from "@tanstack/react-query";
import { useParams } from "react-router-dom";

import { api } from "./api";
import type { Project } from "./types";

export function useProjects() {
  return useQuery({
    queryKey: ["projects"],
    queryFn: () => api<{ projects: Project[] }>("/projects").then((r) => r.projects),
  });
}

/** The project from the URL (:projectId). */
export function useProjectId(): string {
  const { projectId } = useParams();
  if (!projectId) throw new Error("route has no :projectId");
  return projectId;
}
