import { FileQuestion } from "lucide-react";
import { Suspense, lazy, type ReactNode } from "react";
import { Link, Navigate, Route, Routes, useLocation } from "react-router-dom";

import { AppLayout } from "@/components/AppLayout";
import { EmptyState } from "@/components/states";
import { Button } from "@/components/ui/button";
import { Skeleton } from "@/components/ui/skeleton";
import { useAuth } from "@/lib/auth";
import { useProjects } from "@/lib/hooks";
import { AuthPage } from "@/pages/AuthPage";

// Pages are code-split: charting code is fetched only when a page needs it.
const SearchPage = lazy(() => import("@/pages/SearchPage").then((m) => ({ default: m.SearchPage })));
const TailPage = lazy(() => import("@/pages/TailPage").then((m) => ({ default: m.TailPage })));
const SavedQueriesPage = lazy(() => import("@/pages/SavedQueriesPage").then((m) => ({ default: m.SavedQueriesPage })));
const AlertsPage = lazy(() => import("@/pages/AlertsPage").then((m) => ({ default: m.AlertsPage })));
const IngestPage = lazy(() => import("@/pages/IngestPage").then((m) => ({ default: m.IngestPage })));

const page = (el: ReactNode) => <Suspense fallback={<Skeleton className="h-64 w-full" />}>{el}</Suspense>;

function RequireAuth({ children }: { children: ReactNode }) {
  const { user, loading } = useAuth();
  const location = useLocation();
  if (loading) {
    return (
      <div className="flex h-full items-center justify-center">
        <Skeleton className="h-8 w-40" />
      </div>
    );
  }
  if (!user) return <Navigate to="/login" replace state={{ from: location.pathname + location.search }} />;
  return <>{children}</>;
}

/** "/" → first project's search page. */
function Home() {
  const { data, isPending } = useProjects();
  if (isPending) return null;
  const first = data?.[0];
  return first ? <Navigate to={`/p/${first.id}/search`} replace /> : <NotFound />;
}

function NotFound() {
  return (
    <div className="p-10">
      <EmptyState
        icon={FileQuestion}
        title="Page not found"
        action={
          <Button asChild variant="outline">
            <Link to="/">Go home</Link>
          </Button>
        }
      />
    </div>
  );
}

export function App() {
  const { user } = useAuth();
  return (
    <Routes>
      <Route path="/login" element={user ? <Navigate to="/" replace /> : <AuthPage mode="login" />} />
      <Route path="/register" element={user ? <Navigate to="/" replace /> : <AuthPage mode="register" />} />
      <Route
        path="/"
        element={
          <RequireAuth>
            <Home />
          </RequireAuth>
        }
      />
      <Route
        path="/p/:projectId"
        element={
          <RequireAuth>
            <AppLayout />
          </RequireAuth>
        }
      >
        <Route index element={<Navigate to="search" replace />} />
        <Route path="search" element={page(<SearchPage />)} />
        <Route path="tail" element={page(<TailPage />)} />
        <Route path="saved" element={page(<SavedQueriesPage />)} />
        <Route path="alerts" element={page(<AlertsPage />)} />
        <Route path="ingest" element={page(<IngestPage />)} />
      </Route>
      <Route path="*" element={<NotFound />} />
    </Routes>
  );
}
